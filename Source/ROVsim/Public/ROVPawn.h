#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "ROVTypes.h"
#include "ROVPid.h"
#include "ROVNotch.h"
#include "ROVPawn.generated.h"

// "Forward declarations": dizem ao compilador que essas classes existem,
// sem precisar incluir os cabeçalhos inteiros aqui (compila mais rápido).
class UBoxComponent;
class UStaticMeshComponent;
class USpringArmComponent;
class UCameraComponent;
class USpotLightComponent;
class UInputMappingContext;
class UInputAction;
class UROVUdpLinkComponent;
class UROVTcpCommandComponent;
class UROVSensorEmulatorComponent;
class UNiagaraComponent;
struct FInputActionValue;

/**
 * ROV "Doc Ricketts" (MBARI) - veículo operado remotamente.
 *
 * Corpo físico: caixa (UBoxComponent) no tamanho real. O modelo 3D é só visual.
 * Dois modos de controle (Simulador / Demonstração) e duas câmeras (externa / cockpit).
 *
 * A implementação está dividida por assunto:
 *   ROVPawn.cpp            construção, modos, Tick, câmeras, telemetria
 *   ROVPawnPhysics.cpp     ambiente (corrente, swell) e os dois modos de movimento
 *   ROVPawnAutopilots.cpp  auto rumo, auto profundidade/altitude, station keeping
 *   ROVPawnInput.cpp       teclado e gamepad (Enhanced Input criado em C++)
 *   ROVPawnNetwork.cpp     multiplayer (replicação) e assinantes remotos de dados
 */
UCLASS()
class ROVSIM_API AROVPawn : public APawn
{
	GENERATED_BODY()

public:
	AROVPawn();

	virtual void Tick(float DeltaTime) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	// =====================================================================
	// Modos e estado do veículo
	// =====================================================================

	UFUNCTION(BlueprintCallable, Category = "ROV")
	void SetControlMode(EROVControlMode NewMode);

	UFUNCTION(BlueprintCallable, Category = "ROV")
	void SetCameraMode(EROVCameraMode NewMode);

	UFUNCTION(BlueprintCallable, Category = "ROV")
	void SetLightsOn(bool bOn);

	/** Comando do piloto, de -1 a 1 por eixo (X surge, Y sway, Z heave) + yaw */
	UFUNCTION(BlueprintCallable, Category = "ROV")
	void SetPilotCommand(FVector Translation, float Yaw);

	/** Volta o ROV para onde ele nasceu, parado e com os propulsores zerados */
	UFUNCTION(BlueprintCallable, Category = "ROV")
	void ResetToStart();

	EROVControlMode GetControlMode() const { return ControlMode; }
	EROVCameraMode GetCameraMode() const { return CameraMode; }
	bool AreLightsOn() const { return bLightsOn; }
	const FROVTelemetry& GetTelemetry() const { return Telemetry; }

	UROVUdpLinkComponent* GetUdpLink() const { return UdpLink; }
	UROVSensorEmulatorComponent* GetSensors() const { return Sensors; }

	// =====================================================================
	// Ambiente: corrente e swell (ROVPawnPhysics.cpp)
	// =====================================================================

	/** Define a corrente: velocidade em nós e direção para onde a água vai (0 = Norte, 90 = Leste) */
	UFUNCTION(BlueprintCallable, Category = "ROV")
	void SetCurrent(float SpeedKnots, float TowardDeg);

	/** Velocidade da corrente no mundo, em m/s */
	FVector GetCurrentVelocityMs() const;

	/**
	 * Define o swell (ondulação): altura crista-cavado em metros, período em segundos e direção
	 * DE ONDE as ondas vêm (0 = Norte = +X, 90 = Leste = +Y). Altura 0 desliga.
	 * Atenção: é a convenção OPOSTA à da corrente, que usa "para onde vai" (é como cada área fala:
	 * meteorologia/ondas dizem "de onde", oceanografia de corrente diz "para onde").
	 * Os valores são limitados (período 2..30 s, onda no máximo 1/7 do comprimento) - leia os getters.
	 */
	UFUNCTION(BlueprintCallable, Category = "ROV")
	void SetSwell(float HeightM, float PeriodS, float FromDeg);

	bool IsSwellOn() const { return SwellHeightM > 0.f; }
	float GetSwellHeightM() const { return SwellHeightM; }
	float GetSwellPeriodS() const { return SwellPeriodS; }
	float GetSwellFromDeg() const { return SwellFromDeg; }

	/** Comprimento de onda em águas profundas: λ = g·T²/2π (m) */
	float GetSwellWavelengthM() const;

	/** Quanto do movimento da onda chega a esta profundidade: e^(-k·z), de 0 a 1 */
	float GetSwellAttenuation(float DepthM) const;

	/** Velocidade orbital (m/s) e aceleração (m/s²) da água por causa do swell, num ponto do mundo (cm) */
	void GetSwellKinematics(const FVector& LocationCm, FVector& OutVelocityMs, FVector& OutAccelerationMs2) const;

	/** Elevação da superfície por causa do swell, η = a·cos θ, em metros (+ = crista) */
	float GetSwellElevationM(const FVector& LocationCm) const;

	/** Rampa de entrada do swell: 0 ao ligar, 1 depois de 2 períodos (evita o "tranco" de ligar a onda de uma vez) */
	float GetSwellRamp() const;

	/** Velocidade total da água num ponto: corrente + swell, em m/s */
	FVector GetWaterVelocityMs(const FVector& LocationCm) const;

	// =====================================================================
	// Pilotos automáticos (ROVPawnAutopilots.cpp)
	// =====================================================================

	/** Liga/desliga o auto heading. Ao ligar, segura o rumo atual. */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetAutoHeading(bool bEnable);

	/** Liga o auto heading com um rumo alvo (graus, 0 = Norte, 90 = Leste) */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetTargetHeading(float HeadingDeg);

	/** Auto depth: segura a profundidade atual (desliga o auto altitude) */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetAutoDepth(bool bEnable);

	/** Liga o auto depth com uma profundidade alvo, em metros */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetTargetDepth(float DepthM);

	/** Auto altitude: segura a distância atual até o fundo (desliga o auto depth) */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetAutoAltitude(bool bEnable);

	/** Liga o auto altitude com uma altitude alvo, em metros */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetTargetAltitude(float AltitudeM);

	/**
	 * Station keeping (manter posição): segura o ROV parado num ponto do plano (norte, leste),
	 * usando surge e sway. Ao ligar, primeiro freia e grava o ponto onde parou.
	 */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetPositionHold(bool bEnable);

	/** Liga o station keeping num ponto: metros para o Norte (+X) e para o Leste (+Y) da origem do mapa */
	UFUNCTION(BlueprintCallable, Category = "ROV|Autos")
	void SetTargetPosition(float NorthM, float EastM);

	bool IsAutoHeadingOn() const { return bAutoHeading; }
	float GetTargetHeading() const { return TargetHeadingDeg; }
	EROVVerticalAuto GetVerticalAuto() const { return VerticalAuto; }
	float GetTargetDepth() const { return TargetDepthM; }
	float GetTargetAltitude() const { return TargetAltitudeM; }
	bool IsPositionHoldOn() const { return bPositionHold; }
	FVector2D GetTargetPositionM() const { return TargetPositionM; }

	/** Onde o ROV está em relação ao alvo (posição real - alvo), em metros: X = Norte, Y = Leste */
	FVector2D GetPositionOffsetM() const;

	/** Em que fase cada piloto automático está agora (mostrado no HUD) */
	EROVAutoPhase GetHeadingPhase() const;
	EROVAutoPhase GetVerticalPhase() const;
	EROVAutoPhase GetPositionPhase() const;

	// =====================================================================
	// Rede (ROVPawnNetwork.cpp)
	// =====================================================================

	/** true nesta máquina se ela só OBSERVA o ROV (cliente multiplayer): quem simula é o servidor */
	bool IsObserverCopy() const { return GetLocalRole() == ROLE_SimulatedProxy; }

	/**
	 * Assinantes remotos de dados: computadores (ex.: o painel web rodando em outro PC) que pediram
	 * telemetria e sensores UDP pelo comando TCP "TELEMETRY SUBSCRIBE". Além do destino local
	 * (127.0.0.1), a telemetria e os sensores UDP também vão para cada IP desta lista.
	 */
	void AddDataSubscriber(const FIPv4Address& Address);
	void RemoveDataSubscriber(const FIPv4Address& Address);
	const TArray<FIPv4Address>& GetDataSubscribers() const { return DataSubscribers; }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// Multiplayer, modo demo (sem física): a Unreal teleportaria a cópia a cada pacote; guardamos o alvo e suavizamos
	virtual void PostNetReceiveLocationAndRotation() override;
	virtual void PostNetReceiveVelocity(const FVector& NewVelocity) override;

	/** Velocidade do casco (cm/s), com ou sem física. O APawn padrão só sabe ler física ou um "movement
	 *  component" (que o ROV não tem): no modo demo devolvia zero, e zero ia pela rede para os observadores. */
	virtual FVector GetVelocity() const override;

protected:
	virtual void BeginPlay() override;
	virtual void NotifyControllerChanged() override;

	UFUNCTION() void OnRep_LightsOn();
	UFUNCTION() void OnRep_NetState();

	// =====================================================================
	// Componentes
	// =====================================================================

	/** Corpo físico: caixa no tamanho real do Doc Ricketts (3,66 x 1,83 x 2,13 m) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UBoxComponent> Hull;

	/** Modelo 3D (só visual, sem colisão) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UStaticMeshComponent> VisualMesh;

	/** Braço da câmera externa (orbita com o mouse, zoom na roda, colisão e lag) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<USpringArmComponent> SpringArm;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UCameraComponent> ExternalCamera;

	/** Câmera de piloto, na frente do ROV (como a câmera de vídeo do veículo real) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UCameraComponent> CockpitCamera;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<USpotLightComponent> LightLeft;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<USpotLightComponent> LightRight;

	/** Controle externo por UDP (comandos na porta 5000, telemetria na 5001) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UROVUdpLinkComponent> UdpLink;

	/** Comandos com resposta por TCP (porta 5002) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UROVTcpCommandComponent> TcpCommands;

	/** Sensores emulados em NMEA: girobússola e atitude (UDP), DVL (TCP), profundímetro e altímetro (COM) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UROVSensorEmulatorComponent> Sensors;

	/** Neve marinha (Niagara): flocos suspensos em volta da câmera ativa, parados na água (espaço do mundo) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ROV|Componentes")
	TObjectPtr<UNiagaraComponent> MarineSnow;

	// =====================================================================
	// Estado inicial
	// =====================================================================

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV|Modo")
	EROVControlMode ControlMode = EROVControlMode::Simulator;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV|Modo")
	EROVCameraMode CameraMode = EROVCameraMode::External;

	// ReplicatedUsing: quando o valor chega do servidor, o cliente chama OnRep_LightsOn (acende/apaga os faróis lá também)
	UPROPERTY(EditAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_LightsOn, Category = "ROV|Modo")
	bool bLightsOn = true;

	// =====================================================================
	// Ambiente
	// =====================================================================

	UPROPERTY(EditAnywhere, Category = "ROV|Agua")
	float WaterSurfaceZ = 1000.f;      // cm - altura da superfície da água no mundo

	UPROPERTY(EditAnywhere, Category = "ROV|Agua")
	float WaterDensity = 1025.f;       // kg/m³ - água do mar

	/** Velocidade da corrente (1 nó = 0,514 m/s) */
	UPROPERTY(EditAnywhere, Category = "ROV|Agua", meta = (ClampMin = "0.0"))
	float CurrentSpeedKnots = 0.f;

	/** Direção PARA ONDE a corrente vai (convenção oceanográfica). 0 = Norte (+X), 90 = Leste (+Y) */
	UPROPERTY(EditAnywhere, Category = "ROV|Agua")
	float CurrentTowardDeg = 0.f;

	/** Swell: altura da onda, da crista ao cavado (0 = sem swell). A amplitude é a metade. */
	UPROPERTY(EditAnywhere, Category = "ROV|Agua|Swell", meta = (ClampMin = "0.0"))
	float SwellHeightM = 0.f;

	/** Swell: tempo entre duas cristas passando pelo mesmo ponto */
	UPROPERTY(EditAnywhere, Category = "ROV|Agua|Swell", meta = (ClampMin = "2.0", ClampMax = "30.0"))
	float SwellPeriodS = 10.f;

	/** Swell: direção DE ONDE as ondas vêm (oposta à convenção da corrente). 0 = Norte (+X), 90 = Leste (+Y) */
	UPROPERTY(EditAnywhere, Category = "ROV|Agua|Swell")
	float SwellFromDeg = 0.f;

	// =====================================================================
	// Simulador (valores da ficha da MBARI; "estimado" = não publicado)
	// =====================================================================

	/** Volume deslocado. Massa 4763 kg -> 4,66 m³ deixa ~13 kg de flutuação positiva (padrão de segurança de ROVs) */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Empuxo")
	float DisplacedVolume = 4.66f;     // m³

	/** Distância do centro de carena acima do centro de gravidade (BG). Gera o momento que endireita o ROV. */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Empuxo")
	float BuoyancyCenterHeight = 20.f; // cm (estimado)

	/**
	 * Posição no eixo X (para frente) onde a força LATERAL da água atua, em relação ao centro de massa.
	 * Negativo = atrás: a corrente lateral gira a proa para dentro da corrente, como um cata-vento.
	 * Em ROVs reais isso vem do formato assimétrico e do cabo umbilical preso na popa.
	 */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Arrasto")
	float LateralCenterOfPressureX = -30.f; // cm (estimado)

	/** Coeficiente de arrasto por eixo do ROV (X surge, Y sway, Z heave) */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Arrasto")
	FVector DragCoefficients = FVector(1.05f, 1.05f, 1.05f);

	/** Área projetada por eixo: frontal (L x A), lateral (C x A) e vertical (C x L) */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Arrasto")
	FVector ProjectedAreas = FVector(3.90f, 7.80f, 6.70f); // m²

	/** Arrasto linear por eixo (domina em baixa velocidade) */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Arrasto")
	FVector LinearDamping = FVector(500.f, 500.f, 500.f); // N·s/m

	/** Amortecimento angular (roll, pitch, yaw) */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Arrasto")
	FVector AngularDamping = FVector(8000.f, 8000.f, 6000.f); // N·m·s/rad

	/** Massa adicional (água arrastada junto) como fração da massa, por eixo */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Massa adicional")
	FVector AddedMassRatio = FVector(0.4f, 0.7f, 0.9f); // estimado

	/** Inércia adicional, como fração da inércia, por eixo de rotação */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Massa adicional")
	FVector AddedInertiaRatio = FVector(0.5f, 0.5f, 0.5f); // estimado

	/** Empuxo máximo dos propulsores por eixo: surge 650 kgf e heave 550 kgf (MBARI), sway estimado */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Propulsores")
	FVector MaxThrust = FVector(6375.f, 4000.f, 5394.f); // N

	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Propulsores")
	float MaxYawTorque = 3000.f;       // N·m (estimado)

	/** Constante de tempo dos propulsores hidráulicos (atraso entre comando e empuxo) */
	UPROPERTY(EditAnywhere, Category = "ROV|Simulador|Propulsores")
	float ThrusterTimeConstant = 0.25f; // s

	// =====================================================================
	// Demonstração (arcade)
	// =====================================================================

	/** Velocidade máxima por eixo (frente, lado, vertical) */
	UPROPERTY(EditAnywhere, Category = "ROV|Demonstracao")
	FVector DemoMaxSpeed = FVector(8.f, 5.f, 5.f); // m/s

	UPROPERTY(EditAnywhere, Category = "ROV|Demonstracao")
	float DemoYawRate = 90.f;          // °/s

	/** Quão rápido a velocidade alcança o comando (maior = mais "seco") */
	UPROPERTY(EditAnywhere, Category = "ROV|Demonstracao")
	float DemoResponsiveness = 4.f;    // 1/s

	// =====================================================================
	// Câmeras
	// =====================================================================

	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float DesiredArmLength = 900.f;    // cm

	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float MinArmLength = 500.f;

	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float MaxArmLength = 3000.f;

	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float ZoomStep = 150.f;            // cm por "clique" da roda

	/** Graus por unidade de movimento do mouse na câmera de cockpit (pan/tilt).
	 *  2.5 = mesma sensibilidade da câmera externa (escala de input legada do projeto). */
	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float CockpitLookSensitivity = 2.5f;

	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float CockpitPanLimit = 100.f;     // ° para cada lado

	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float CockpitTiltMin = -70.f;

	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float CockpitTiltMax = 30.f;

	/** Velocidade da câmera com o D-pad do gamepad */
	UPROPERTY(EditAnywhere, Category = "ROV|Camera")
	float GamepadLookSpeed = 90.f;     // °/s

private:
	// --- ROVPawn.cpp ---
	void UpdateCameras(float DeltaTime);
	void UpdateTelemetry();

	// --- ROVPawnPhysics.cpp ---
	void TickSimulator(float DeltaTime);
	void TickDemo(float DeltaTime);
	float GetSubmergedFraction() const;
	/** Fase θ da onda num ponto e a direção de propagação (para onde as ondas vão) */
	float GetSwellPhase(const FVector& LocationCm, FVector2D& OutDirection) const;

	// --- ROVPawnAutopilots.cpp ---
	void UpdateAutopilots(float DeltaTime);
	void UpdateAutoHeading(float DeltaTime);
	void UpdateAutoVertical(float DeltaTime);
	void UpdateAutoPosition(float DeltaTime);
	/** Frequência que o filtro de ondas apaga (rad/s): a do swell, ou 0 (sem filtro) sem swell */
	double GetWaveFilterOmega() const;
	/** Zera a memória de todos os filtros de onda (depois de um teletransporte, por exemplo) */
	void ResetWaveFilters();

	// --- ROVPawnInput.cpp ---
	void BuildInputMappings();
	void ApplyCameraLimits();
	bool IsLocalPilotingBlocked() const;
	void OnSurge(const FInputActionValue& Value);
	void OnSway(const FInputActionValue& Value);
	void OnHeave(const FInputActionValue& Value);
	void OnYaw(const FInputActionValue& Value);
	void OnLook(const FInputActionValue& Value);
	void OnLookPad(const FInputActionValue& Value);
	void OnZoom(const FInputActionValue& Value);
	void OnToggleCamera();
	void OnToggleMode();
	void OnToggleLights();
	void OnToggleTelemetry();
	void OnResetHeld();
	void OnToggleAutoHeading();
	void OnToggleAutoDepth();
	void OnToggleAutoAltitude();
	void OnToggleAutoPosition();

	UPROPERTY(Transient) TObjectPtr<UInputMappingContext> InputContext;
	UPROPERTY(Transient) TObjectPtr<UInputAction> SurgeAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> SwayAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> HeaveAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> YawAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> LookAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> LookPadAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> ZoomAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> ToggleCameraAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> ToggleModeAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> ToggleLightsAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> ToggleTelemetryAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> ResetAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> AutoHeadingAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> AutoDepthAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> AutoAltitudeAction;
	UPROPERTY(Transient) TObjectPtr<UInputAction> AutoPositionAction;

	// --- ROVPawnNetwork.cpp ---
	void FillNetState();
	void SmoothObserverCopy(float DeltaTime);

	// =====================================================================
	// Estado
	// =====================================================================

	FVector PilotTranslation = FVector::ZeroVector; // comando do piloto, -1..1
	float PilotYaw = 0.f;
	FVector TranslationCommand = FVector::ZeroVector; // surge, sway e heave que vão para os propulsores (piloto ou autos)
	float YawCommand = 0.f;                           // yaw que vai para os propulsores (piloto ou auto rumo)
	FVector FilteredThrust = FVector::ZeroVector;   // comando depois do atraso dos propulsores
	float FilteredYaw = 0.f;
	FVector DemoVelocityMs = FVector::ZeroVector;   // velocidade no modo demonstração (mundo)
	float DemoYawRateDeg = 0.f;
	float LastCameraYaw = 0.f;
	FRotator CockpitPanTilt = FRotator::ZeroRotator;
	FROVTelemetry Telemetry;
	FTransform StartTransform; // onde o ROV nasceu (usado pelo RESET)
	float SwellStartTime = 0.f; // quando o swell foi ligado (para a rampa de entrada)

	// --- Auto rumo: PID. Kp = 0,08 por grau, Ki = 0,01 por grau·s, Kd = 0,10 por grau/s.
	// O I entrou para o station keeping: com o ROV PARADO contra uma corrente de lado, o efeito
	// cata-vento puxa a proa o tempo todo (~14% do yaw com 1 nó). Só com P, sobrava ~2° de erro fixo.
	// (Derivando junto com a corrente não aparece: sem água passando pelo casco, não há cata-vento.)
	FROVPid HeadingPid = FROVPid(0.08f, 0.01f, 0.10f);
	bool bAutoHeading = false;
	bool bHeadingSettling = false; // "segura onde parar": freia antes de gravar o alvo
	float TargetHeadingDeg = 0.f;

	// --- Auto profundidade/altitude: PID com I (a flutuação positiva é uma força constante).
	// O limite do I (0,1) é configurado no construtor. Com swell, UpdateAutoVertical troca para ganhos mais lentos.
	FROVPid DepthPid = FROVPid(0.8f, 0.08f, 1.5f);
	EROVVerticalAuto VerticalAuto = EROVVerticalAuto::Off;
	bool bVerticalSettling = false;
	float TargetDepthM = 0.f;
	float TargetAltitudeM = 0.f;

	// --- Station keeping: um PID por eixo do MUNDO (Norte, Leste). No mundo, e não no casco, porque a
	// corrente é fixa no mundo: o I que aprendeu a força dela continua valendo quando o ROV gira.
	// Saída em frações de MaxThrust.Y (sway, o eixo mais fraco); ganhos e limites no construtor.
	FROVPid NorthPid = FROVPid(0.18f, 0.03f, 1.0f);
	FROVPid EastPid = FROVPid(0.18f, 0.03f, 1.0f);
	bool bPositionHold = false;
	bool bPositionSettling = false;
	float PositionSettlingTime = 0.f; // s freando (limite: com corrente, só o D nunca zera a velocidade)
	FVector2D TargetPositionM = FVector2D::ZeroVector;
	FVector2D FilteredPositionM = FVector2D::ZeroVector;
	FVector2D FilteredVelocityMs = FVector2D::ZeroVector;

	// --- Filtros de ondas (notch na frequência do swell): sem eles, os autos correriam atrás de cada onda
	FROVNotchFilter WaveFilterPosN, WaveFilterPosE, WaveFilterVelN, WaveFilterVelE;   // station keeping
	FROVNotchFilter WaveFilterDepth, WaveFilterAltitude, WaveFilterVerticalSpeed;     // auto vertical

	// --- Rede
	// Multiplayer: preenchido pelo servidor a cada frame; nos observadores, OnRep_NetState copia para os membros acima
	UPROPERTY(ReplicatedUsing = OnRep_NetState)
	FROVNetState NetState;

	// Cópia do observador no modo demo: último estado recebido, para prever o movimento entre pacotes
	FVector NetTargetLocation = FVector::ZeroVector;   // cm
	FRotator NetTargetRotation = FRotator::ZeroRotator;
	FVector NetTargetVelocity = FVector::ZeroVector;   // cm/s
	double NetTargetTime = 0.0;                        // quando o pacote chegou
	bool bHasNetTarget = false;

	TArray<FIPv4Address> DataSubscribers; // ver AddDataSubscriber
};
