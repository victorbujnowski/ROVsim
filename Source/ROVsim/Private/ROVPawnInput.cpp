// =============================================================================
// AROVPawn: teclado e gamepad (Enhanced Input criado em C++, sem depender de assets).
//
// Teclado  W/S surge · A/D sway · E/Q heave · setas yaw · mouse olha · roda zoom
//          C câmera · M modo · L luzes · T telemetria · H/J/K/P autos · segurar R reset
// Gamepad  layout BlueROV2/ArduSub: stick esq. heave/yaw, stick dir. surge/sway, D-pad câmera,
//          RB/LB zoom, Y câmera, X luzes, Menu modo, View telemetria, L3/R3 autos, segurar B reset
// =============================================================================

#include "ROVPawn.h"

#include "Camera/PlayerCameraManager.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "InputTriggers.h"
#include "ROVUdpLinkComponent.h"

// =============================================================================
// Mapeamento
// =============================================================================

void AROVPawn::BuildInputMappings()
{
	if (InputContext)
	{
		return;
	}

	InputContext = NewObject<UInputMappingContext>(this, TEXT("IMC_ROV_Runtime"));

	auto MakeAction = [this](const TCHAR* Name, EInputActionValueType Type)
	{
		UInputAction* Action = NewObject<UInputAction>(this, Name);
		Action->ValueType = Type;
		return Action;
	};

	// Mapeia uma tecla; bNegate inverte o sinal (ex.: S = surge negativo)
	auto Map = [this](UInputAction* Action, const FKey& Key, bool bNegate = false)
	{
		FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(Action, Key);
		if (bNegate)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(InputContext));
		}
	};

	// Mapeia um eixo analógico do gamepad: zona morta + curva de resposta
	auto MapStick = [this](UInputAction* Action, const FKey& Key)
	{
		FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(Action, Key);

		// Zona morta: ignora os primeiros 15% (o stick nunca volta exatamente ao zero)
		UInputModifierDeadZone* DeadZone = NewObject<UInputModifierDeadZone>(InputContext);
		DeadZone->Type = EDeadZoneType::Axial;
		DeadZone->LowerThreshold = 0.15f;
		Mapping.Modifiers.Add(DeadZone);

		// Curva quadrática: precisão perto do centro, potência total no fim do curso
		UInputModifierResponseCurveExponential* Curve = NewObject<UInputModifierResponseCurveExponential>(InputContext);
		Curve->CurveExponent = FVector(2.f, 2.f, 1.f);
		Mapping.Modifiers.Add(Curve);
	};

	// --- Movimento ---
	SurgeAction = MakeAction(TEXT("IA_Surge_Runtime"), EInputActionValueType::Axis1D);
	Map(SurgeAction, EKeys::W);
	Map(SurgeAction, EKeys::S, true);
	MapStick(SurgeAction, EKeys::Gamepad_RightY);

	SwayAction = MakeAction(TEXT("IA_Sway_Runtime"), EInputActionValueType::Axis1D);
	Map(SwayAction, EKeys::D);
	Map(SwayAction, EKeys::A, true);
	MapStick(SwayAction, EKeys::Gamepad_RightX);

	HeaveAction = MakeAction(TEXT("IA_Heave_Runtime"), EInputActionValueType::Axis1D);
	Map(HeaveAction, EKeys::E);
	Map(HeaveAction, EKeys::Q, true);
	MapStick(HeaveAction, EKeys::Gamepad_LeftY);

	YawAction = MakeAction(TEXT("IA_Yaw_Runtime"), EInputActionValueType::Axis1D);
	Map(YawAction, EKeys::Right);
	Map(YawAction, EKeys::Left, true);
	MapStick(YawAction, EKeys::Gamepad_LeftX);

	// --- Câmera ---
	// Mouse: Y invertido para "mouse para cima = olhar para cima"
	LookAction = MakeAction(TEXT("IA_Look_Runtime"), EInputActionValueType::Axis2D);
	{
		FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(LookAction, EKeys::Mouse2D);
		UInputModifierNegate* NegateY = NewObject<UInputModifierNegate>(InputContext);
		NegateY->bX = false;
		NegateY->bY = true;
		NegateY->bZ = false;
		Mapping.Modifiers.Add(NegateY);
	}

	// D-pad: direita/esquerda já caem no eixo X; cima/baixo passam pelo "Swizzle", que troca X por Y
	LookPadAction = MakeAction(TEXT("IA_LookPad_Runtime"), EInputActionValueType::Axis2D);
	Map(LookPadAction, EKeys::Gamepad_DPad_Right);
	Map(LookPadAction, EKeys::Gamepad_DPad_Left, true);
	for (const FKey& Key : { EKeys::Gamepad_DPad_Up, EKeys::Gamepad_DPad_Down })
	{
		FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(LookPadAction, Key);
		Mapping.Modifiers.Add(NewObject<UInputModifierSwizzleAxis>(InputContext)); // padrão YXZ: X vira Y
		if (Key == EKeys::Gamepad_DPad_Down)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(InputContext));
		}
	}

	ZoomAction = MakeAction(TEXT("IA_Zoom_Runtime"), EInputActionValueType::Axis1D);
	Map(ZoomAction, EKeys::MouseWheelAxis);
	// Gamepad: RB aproxima, LB afasta. "Pressed" dispara uma vez por aperto (um passo de zoom).
	for (const FKey& Key : { EKeys::Gamepad_RightShoulder, EKeys::Gamepad_LeftShoulder })
	{
		FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(ZoomAction, Key);
		Mapping.Triggers.Add(NewObject<UInputTriggerPressed>(InputContext));
		if (Key == EKeys::Gamepad_LeftShoulder)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(InputContext));
		}
	}

	// --- Botões liga/desliga ---
	ToggleCameraAction = MakeAction(TEXT("IA_ToggleCamera_Runtime"), EInputActionValueType::Boolean);
	Map(ToggleCameraAction, EKeys::C);
	Map(ToggleCameraAction, EKeys::Gamepad_FaceButton_Top);

	ToggleModeAction = MakeAction(TEXT("IA_ToggleMode_Runtime"), EInputActionValueType::Boolean);
	Map(ToggleModeAction, EKeys::M);
	Map(ToggleModeAction, EKeys::Gamepad_Special_Right);

	ToggleLightsAction = MakeAction(TEXT("IA_ToggleLights_Runtime"), EInputActionValueType::Boolean);
	Map(ToggleLightsAction, EKeys::L);
	Map(ToggleLightsAction, EKeys::Gamepad_FaceButton_Left);

	// Telemetria (UDP 5001 para o painel web): T no teclado, botão View/Back no gamepad
	ToggleTelemetryAction = MakeAction(TEXT("IA_ToggleTelemetry_Runtime"), EInputActionValueType::Boolean);
	Map(ToggleTelemetryAction, EKeys::T);
	Map(ToggleTelemetryAction, EKeys::Gamepad_Special_Left);

	// Autos: H rumo (L3), J profundidade (R3), K altitude, P posição
	AutoHeadingAction = MakeAction(TEXT("IA_AutoHeading_Runtime"), EInputActionValueType::Boolean);
	Map(AutoHeadingAction, EKeys::H);
	Map(AutoHeadingAction, EKeys::Gamepad_LeftThumbstick);

	AutoDepthAction = MakeAction(TEXT("IA_AutoDepth_Runtime"), EInputActionValueType::Boolean);
	Map(AutoDepthAction, EKeys::J);
	Map(AutoDepthAction, EKeys::Gamepad_RightThumbstick);

	AutoAltitudeAction = MakeAction(TEXT("IA_AutoAltitude_Runtime"), EInputActionValueType::Boolean);
	Map(AutoAltitudeAction, EKeys::K);

	AutoPositionAction = MakeAction(TEXT("IA_AutoPosition_Runtime"), EInputActionValueType::Boolean);
	Map(AutoPositionAction, EKeys::P);

	// Reset: segurar B / Círculo (ou R no teclado) por 1 segundo
	ResetAction = MakeAction(TEXT("IA_Reset_Runtime"), EInputActionValueType::Boolean);
	for (const FKey& Key : { EKeys::Gamepad_FaceButton_Right, EKeys::R })
	{
		FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(ResetAction, Key);
		UInputTriggerHold* Hold = NewObject<UInputTriggerHold>(InputContext);
		Hold->HoldTimeThreshold = 1.f;
		Hold->bIsOneShot = true; // dispara uma vez, e não a cada frame enquanto segura
		Mapping.Triggers.Add(Hold);
	}
}

void AROVPawn::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(PlayerInputComponent);
	if (!Input)
	{
		UE_LOG(LogROV, Error, TEXT("O projeto não está usando o Enhanced Input Component"));
		return;
	}

	BuildInputMappings();

	// Eixos: Triggered enquanto pressiona, Completed ao soltar (valor volta a 0)
	for (const ETriggerEvent Event : { ETriggerEvent::Triggered, ETriggerEvent::Completed })
	{
		Input->BindAction(SurgeAction, Event, this, &AROVPawn::OnSurge);
		Input->BindAction(SwayAction, Event, this, &AROVPawn::OnSway);
		Input->BindAction(HeaveAction, Event, this, &AROVPawn::OnHeave);
		Input->BindAction(YawAction, Event, this, &AROVPawn::OnYaw);
	}
	Input->BindAction(LookAction, ETriggerEvent::Triggered, this, &AROVPawn::OnLook);
	Input->BindAction(LookPadAction, ETriggerEvent::Triggered, this, &AROVPawn::OnLookPad);
	Input->BindAction(ZoomAction, ETriggerEvent::Triggered, this, &AROVPawn::OnZoom);

	// Botões: Started dispara uma vez por toque
	Input->BindAction(ToggleCameraAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleCamera);
	Input->BindAction(ToggleModeAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleMode);
	Input->BindAction(ToggleLightsAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleLights);
	Input->BindAction(ToggleTelemetryAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleTelemetry);
	Input->BindAction(AutoHeadingAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleAutoHeading);
	Input->BindAction(AutoDepthAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleAutoDepth);
	Input->BindAction(AutoAltitudeAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleAutoAltitude);
	Input->BindAction(AutoPositionAction, ETriggerEvent::Started, this, &AROVPawn::OnToggleAutoPosition);
	// Com o gatilho "Hold", Triggered só acontece depois de segurar o botão pelo tempo definido
	Input->BindAction(ResetAction, ETriggerEvent::Triggered, this, &AROVPawn::OnResetHeld);
}

void AROVPawn::NotifyControllerChanged()
{
	Super::NotifyControllerChanged();

	if (APlayerController* PC = Cast<APlayerController>(Controller))
	{
		BuildInputMappings();
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem =
			ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->AddMappingContext(InputContext, 0);
		}

		ApplyCameraLimits();
		PC->SetControlRotation(FRotator(-15.f, GetActorRotation().Yaw, 0.f));
		LastCameraYaw = GetActorRotation().Yaw;
	}
}

void AROVPawn::ApplyCameraLimits()
{
	// Limita o quanto a câmera externa pode olhar para cima/baixo
	if (const APlayerController* PC = Cast<APlayerController>(Controller))
	{
		if (PC->PlayerCameraManager)
		{
			PC->PlayerCameraManager->ViewPitchMin = -80.f;
			PC->PlayerCameraManager->ViewPitchMax = 45.f;
		}
	}
}

bool AROVPawn::IsLocalPilotingBlocked() const
{
	// Com o controle remoto ativo (comandos UDP chegando), quem pilota é o console remoto. Teclado e gamepad
	// ficam bloqueados para o ROV não receber duas ordens ao mesmo tempo (o último a escrever ganharia,
	// e o comando "pularia" entre os dois). Câmera e telemetria continuam livres: não mudam o veículo.
	// Quando os comandos param (watchdog de 0,5 s), o controle volta sozinho para o local.
	return UdpLink && UdpLink->IsRemoteActive();
}

// =============================================================================
// Movimento
// =============================================================================

void AROVPawn::OnSurge(const FInputActionValue& Value)
{
	if (!IsLocalPilotingBlocked()) { PilotTranslation.X = FMath::Clamp(Value.Get<float>(), -1.f, 1.f); }
}

void AROVPawn::OnSway(const FInputActionValue& Value)
{
	if (!IsLocalPilotingBlocked()) { PilotTranslation.Y = FMath::Clamp(Value.Get<float>(), -1.f, 1.f); }
}

void AROVPawn::OnHeave(const FInputActionValue& Value)
{
	if (!IsLocalPilotingBlocked()) { PilotTranslation.Z = FMath::Clamp(Value.Get<float>(), -1.f, 1.f); }
}

void AROVPawn::OnYaw(const FInputActionValue& Value)
{
	if (!IsLocalPilotingBlocked()) { PilotYaw = FMath::Clamp(Value.Get<float>(), -1.f, 1.f); }
}

// =============================================================================
// Câmera
// =============================================================================

void AROVPawn::OnLook(const FInputActionValue& Value)
{
	const FVector2D Look = Value.Get<FVector2D>();

	if (CameraMode == EROVCameraMode::External)
	{
		// Orbita o spring arm
		AddControllerYawInput(Look.X);
		AddControllerPitchInput(Look.Y);
	}
	else
	{
		// Pan/tilt da câmera de vídeo, com os limites mecânicos de uma câmera real
		CockpitPanTilt.Yaw = FMath::Clamp(CockpitPanTilt.Yaw + Look.X * CockpitLookSensitivity, -CockpitPanLimit, CockpitPanLimit);
		CockpitPanTilt.Pitch = FMath::Clamp(CockpitPanTilt.Pitch - Look.Y * CockpitLookSensitivity, CockpitTiltMin, CockpitTiltMax);
	}
}

void AROVPawn::OnLookPad(const FInputActionValue& Value)
{
	// D-pad é digital (0 ou 1). Multiplicar pelo tempo do frame transforma em "graus por segundo":
	// a câmera gira na mesma velocidade com 30 ou 120 FPS.
	const FVector2D Step = Value.Get<FVector2D>() * GamepadLookSpeed * GetWorld()->GetDeltaSeconds();

	if (CameraMode == EROVCameraMode::External)
	{
		if (Controller)
		{
			FRotator Rotation = Controller->GetControlRotation();
			Rotation.Yaw += Step.X;
			Rotation.Pitch = FMath::ClampAngle(Rotation.Pitch + Step.Y, -80.f, 45.f);
			Controller->SetControlRotation(Rotation);
		}
	}
	else
	{
		CockpitPanTilt.Yaw = FMath::Clamp(CockpitPanTilt.Yaw + Step.X, -CockpitPanLimit, CockpitPanLimit);
		CockpitPanTilt.Pitch = FMath::Clamp(CockpitPanTilt.Pitch + Step.Y, CockpitTiltMin, CockpitTiltMax);
	}
}

void AROVPawn::OnZoom(const FInputActionValue& Value)
{
	DesiredArmLength = FMath::Clamp(DesiredArmLength - Value.Get<float>() * ZoomStep, MinArmLength, MaxArmLength);
}

void AROVPawn::OnToggleCamera()
{
	SetCameraMode(CameraMode == EROVCameraMode::External ? EROVCameraMode::Cockpit : EROVCameraMode::External);
}

// =============================================================================
// Botões do veículo
// =============================================================================

void AROVPawn::OnToggleMode()
{
	if (!IsLocalPilotingBlocked())
	{
		SetControlMode(ControlMode == EROVControlMode::Simulator ? EROVControlMode::Demo : EROVControlMode::Simulator);
	}
}

void AROVPawn::OnToggleLights()
{
	if (!IsLocalPilotingBlocked())
	{
		SetLightsOn(!bLightsOn);
	}
}

void AROVPawn::OnToggleTelemetry()
{
	if (UdpLink)
	{
		UdpLink->SetTelemetryEnabled(!UdpLink->IsTelemetryEnabled());
	}
}

void AROVPawn::OnResetHeld()
{
	if (!IsLocalPilotingBlocked())
	{
		ResetToStart();
	}
}

void AROVPawn::OnToggleAutoHeading()
{
	if (!IsLocalPilotingBlocked())
	{
		SetAutoHeading(!bAutoHeading);
	}
}

void AROVPawn::OnToggleAutoDepth()
{
	if (!IsLocalPilotingBlocked())
	{
		SetAutoDepth(VerticalAuto != EROVVerticalAuto::Depth);
	}
}

void AROVPawn::OnToggleAutoAltitude()
{
	if (!IsLocalPilotingBlocked())
	{
		SetAutoAltitude(VerticalAuto != EROVVerticalAuto::Altitude);
	}
}

void AROVPawn::OnToggleAutoPosition()
{
	if (!IsLocalPilotingBlocked())
	{
		SetPositionHold(!bPositionHold);
	}
}
