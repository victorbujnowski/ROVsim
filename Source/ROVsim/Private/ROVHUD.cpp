#include "ROVHUD.h"

#include "ROVPawn.h"
#include "ROVPlayerController.h"
#include "ROVSensorEmulatorComponent.h"
#include "ROVUdpLinkComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"

namespace
{
	constexpr float LineHeight = 17.f;
	constexpr float Padding = 10.f;
	constexpr float ColumnGap = 16.f;
	constexpr float Margin = 20.f;
	constexpr float SectionGap = 10.f;
	constexpr float RightColumnWidth = 540.f; // todas as seções da direita com a mesma largura

	const FLinearColor PanelColor(0.f, 0.02f, 0.05f, 0.68f);
	const FLinearColor LabelColor(0.78f, 0.84f, 0.88f);
	const FLinearColor HintColor(0.52f, 0.60f, 0.65f);
	const FLinearColor GoodColor(0.45f, 1.f, 0.55f);
	const FLinearColor WarnColor(1.f, 0.75f, 0.3f);

	/** 16 pontos da rosa dos ventos (L = Leste, O = Oeste) */
	const TCHAR* Cardinal(float HeadingDeg)
	{
		static const TCHAR* Names[16] = {
			TEXT("N"), TEXT("NNE"), TEXT("NE"), TEXT("ENE"), TEXT("L"), TEXT("ESE"), TEXT("SE"), TEXT("SSE"),
			TEXT("S"), TEXT("SSO"), TEXT("SO"), TEXT("OSO"), TEXT("O"), TEXT("ONO"), TEXT("NO"), TEXT("NNO") };
		return Names[FMath::RoundToInt(FRotator::ClampAxis(HeadingDeg) / 22.5f) % 16];
	}

	/** Fase do auto: o nome e a cor dizem ao piloto o que o auto está fazendo AGORA */
	const TCHAR* PhaseName(EROVAutoPhase Phase)
	{
		switch (Phase)
		{
		case EROVAutoPhase::Adjusting: return TEXT("AJUSTANDO");
		case EROVAutoPhase::Braking:   return TEXT("FREANDO");
		case EROVAutoPhase::Holding:   return TEXT("SEGURANDO");
		case EROVAutoPhase::NoBottom:  return TEXT("SEM FUNDO");
		default:                       return TEXT("desligado");
		}
	}

	FLinearColor PhaseColor(EROVAutoPhase Phase)
	{
		switch (Phase)
		{
		case EROVAutoPhase::Adjusting: return FLinearColor(0.45f, 0.8f, 1.f); // azul: o piloto manda
		case EROVAutoPhase::Braking:   return WarnColor;                        // laranja: freando
		case EROVAutoPhase::Holding:   return GoodColor;                        // verde: segurando o alvo
		case EROVAutoPhase::NoBottom:  return WarnColor;
		default:                       return HintColor;
		}
	}
}

// =============================================================================
// HUD
// =============================================================================

void AROVHUD::DrawHUD()
{
	Super::DrawHUD();

	// Piloto: o próprio pawn. Observador (multiplayer): o ROV do servidor, achado pelo controller.
	const AROVPlayerController* PC = Cast<AROVPlayerController>(PlayerOwner);
	FHudFrame Frame;
	Frame.ROV = PC ? PC->FindROV() : Cast<AROVPawn>(GetOwningPawn());
	if (!Frame.ROV || !Canvas)
	{
		return;
	}
	Frame.bSim = Frame.ROV->GetControlMode() == EROVControlMode::Simulator;
	Frame.bCockpit = Frame.ROV->GetCameraMode() == EROVCameraMode::Cockpit;
	Frame.bObserver = PC && PC->IsObserver();
	Frame.Accent = Frame.bSim ? FLinearColor(0.35f, 0.95f, 1.f) : FLinearColor(1.f, 0.8f, 0.3f);

	// Coluna da esquerda: navegação e velocidade. Coluna da direita: propulsores, autos, ambiente, sensores.
	const float TopY = Margin + DrawStatus(Frame) + SectionGap;
	float LeftY = TopY;
	LeftY += DrawNavigation(Frame, LeftY) + SectionGap;
	LeftY += DrawVelocity(Frame, LeftY) + SectionGap;

	float RightY = TopY;
	RightY += DrawThrusters(Frame, RightY) + SectionGap;
	RightY += DrawAutopilots(Frame, RightY) + SectionGap;
	RightY += DrawEnvironment(Frame, RightY) + SectionGap;
	RightY += DrawSensors(Frame, RightY) + SectionGap;

	DrawHelp(Frame);
	if (Frame.bCockpit)
	{
		DrawCockpitReticle();
	}
}

// =============================================================================
// Seções
// =============================================================================

float AROVHUD::DrawStatus(const FHudFrame& Frame)
{
	const AROVPawn& ROV = *Frame.ROV;
	const UROVUdpLinkComponent* UdpLink = ROV.GetUdpLink();
	const bool bRemote = UdpLink && UdpLink->IsRemoteActive();

	// Telemetria: liga/desliga com T. No observador quem envia é o servidor, então não há o que mostrar.
	FString Telemetry = TEXT("no servidor");
	if (!Frame.bObserver && UdpLink)
	{
		const int32 Remotes = ROV.GetDataSubscribers().Num();
		const FString RemoteText = Remotes > 0 ? FString::Printf(TEXT(" + %d PC remoto"), Remotes) : FString();
		Telemetry = UdpLink->IsTelemetryEnabled()
			? FString::Printf(TEXT("ligada %.0f Hz%s"), UdpLink->GetTelemetryRateHz(), *RemoteText)
			: FString(TEXT("DESLIGADA (T liga)"));
	}

	const TCHAR* Camera = Frame.bCockpit ? TEXT("cockpit (vídeo do ROV)")
		: Frame.bObserver ? TEXT("livre (órbita em volta do ROV)") : TEXT("externa");
	const TCHAR* Control = Frame.bObserver ? TEXT("OBSERVADOR (multiplayer: só assiste)")
		: bRemote ? TEXT("REMOTO (UDP 5000) · teclado/gamepad bloqueados") : TEXT("local");

	return DrawStatusBar({
		{ TEXT("MODO"),       Frame.bSim ? TEXT("SIMULADOR (física real)") : TEXT("DEMONSTRAÇÃO (arcade, sem física)") },
		{ TEXT("CÂMERA"),     Camera },
		{ TEXT("LUZES"),      ROV.AreLightsOn() ? TEXT("ligadas") : TEXT("desligadas") },
		{ TEXT("TELEMETRIA"), Telemetry },
		{ TEXT("CONTROLE"),   Control },
	}, Margin, Margin, Frame.Accent);
}

float AROVHUD::DrawNavigation(const FHudFrame& Frame, float Y)
{
	const FROVTelemetry& T = Frame.ROV->GetTelemetry();
	const bool bBottom = T.AltitudeM >= 0.f;
	return DrawSection(TEXT("NAVEGAÇÃO"), {
		{ TEXT("Profundidade"), FString::Printf(TEXT("%.1f m"), T.DepthM), TEXT("abaixo da superfície") },
		{ TEXT("Altitude"),     bBottom ? FString::Printf(TEXT("%.1f m"), T.AltitudeM) : FString(TEXT("--")),
		                        bBottom ? TEXT("distância até o fundo (altímetro)") : TEXT("fundo fora do alcance (> 100 m)") },
		{ TEXT("Rumo"),         FString::Printf(TEXT("%05.1f°  %s"), T.HeadingDeg, Cardinal(T.HeadingDeg)), TEXT("para onde a proa aponta (0° = Norte)") },
		{ TEXT("Pitch"),        FString::Printf(TEXT("%+.1f°"), T.PitchDeg), TEXT("inclinação da proa (+ = proa para cima)") },
		{ TEXT("Roll"),         FString::Printf(TEXT("%+.1f°"), T.RollDeg),  TEXT("inclinação lateral") },
	}, Margin, Y, false, Frame.Accent);
}

float AROVHUD::DrawVelocity(const FHudFrame& Frame, float Y)
{
	const FROVTelemetry& T = Frame.ROV->GetTelemetry();
	const FVector& V = T.LocalVelocityMs;
	const float Horizontal = FVector2D(V.X, V.Y).Size();
	return DrawSection(TEXT("VELOCIDADE  (em relação ao fundo)"), {
		{ TEXT("Avanço (surge)"),   FString::Printf(TEXT("%+.2f m/s"), V.X), TEXT("+ = para frente") },
		{ TEXT("Lateral (sway)"),   FString::Printf(TEXT("%+.2f m/s"), V.Y), TEXT("+ = para a direita") },
		{ TEXT("Vertical (heave)"), FString::Printf(TEXT("%+.2f m/s"), V.Z), TEXT("+ = subindo") },
		{ TEXT("Horizontal"),       FString::Printf(TEXT("%.2f m/s  (%.2f nós)"), Horizontal, Horizontal * ROVUnits::KnotsPerMs), TEXT("velocidade sobre o fundo") },
		{ TEXT("Giro (yaw)"),       FString::Printf(TEXT("%+.1f °/s"), T.YawRateDegS), TEXT("+ = girando para a direita") },
	}, Margin, Y, false, Frame.Accent);
}

float AROVHUD::DrawThrusters(const FHudFrame& Frame, float Y)
{
	const FROVTelemetry& T = Frame.ROV->GetTelemetry();
	return DrawBars(
		Frame.bSim ? TEXT("PROPULSORES") : TEXT("COMANDO"),
		Frame.bSim ? TEXT("empuxo aplicado, em % do máximo") : TEXT("modo demo: comando direto, sem física"),
		{
			// FVector guarda double; a inicialização com { } não aceita reduzir para float sem cast explícito
			{ TEXT("Avanço"),   static_cast<float>(T.ThrustPercent.X) },
			{ TEXT("Lateral"),  static_cast<float>(T.ThrustPercent.Y) },
			{ TEXT("Vertical"), static_cast<float>(T.ThrustPercent.Z) },
			{ TEXT("Giro"),     T.YawThrustPercent },
		}, Canvas->ClipX - Margin, Y, Frame.Accent);
}

float AROVHUD::DrawAutopilots(const FHudFrame& Frame, float Y)
{
	const AROVPawn& ROV = *Frame.ROV;
	const FROVTelemetry& T = ROV.GetTelemetry();

	const EROVAutoPhase HeadingPhase = ROV.GetHeadingPhase();
	FHudRow Heading{ TEXT("Rumo"), PhaseName(HeadingPhase), TEXT("H  /  L3  /  AUTO HEADING"), PhaseColor(HeadingPhase) };
	if (HeadingPhase != EROVAutoPhase::Off)
	{
		Heading.Value = FString::Printf(TEXT("%s  %05.1f°"), PhaseName(HeadingPhase), ROV.GetTargetHeading());
		Heading.Hint = FString::Printf(TEXT("desvio %+.1f°"), FMath::FindDeltaAngleDegrees(ROV.GetTargetHeading(), T.HeadingDeg));
	}

	const EROVAutoPhase VerticalPhase = ROV.GetVerticalPhase();
	FHudRow Vertical{ TEXT("Vertical"), PhaseName(VerticalPhase), TEXT("J prof.  /  K alt.  /  AUTO DEPTH|ALT"), PhaseColor(VerticalPhase) };
	if (ROV.GetVerticalAuto() == EROVVerticalAuto::Depth)
	{
		Vertical.Value = FString::Printf(TEXT("%s  prof. %.1f m"), PhaseName(VerticalPhase), ROV.GetTargetDepth());
		Vertical.Hint = FString::Printf(TEXT("desvio %+.2f m  (+ = mais fundo)"), T.DepthM - ROV.GetTargetDepth());
	}
	else if (ROV.GetVerticalAuto() == EROVVerticalAuto::Altitude)
	{
		Vertical.Value = FString::Printf(TEXT("%s  alt. %.1f m"), PhaseName(VerticalPhase), ROV.GetTargetAltitude());
		Vertical.Hint = VerticalPhase == EROVAutoPhase::NoBottom
			? FString(TEXT("altímetro sem fundo: o piloto controla"))
			: FString::Printf(TEXT("desvio %+.2f m  (+ = mais alto)"), T.AltitudeM - ROV.GetTargetAltitude());
	}

	const EROVAutoPhase PositionPhase = ROV.GetPositionPhase();
	FHudRow Position{ TEXT("Posição"), PhaseName(PositionPhase), TEXT("P  /  AUTO POS  (segura parado contra a corrente)"), PhaseColor(PositionPhase) };
	if (PositionPhase != EROVAutoPhase::Off)
	{
		const FVector2D Target = ROV.GetTargetPositionM();
		const FVector2D Offset = ROV.GetPositionOffsetM();
		const float OffsetDir = FRotator::ClampAxis(FMath::RadiansToDegrees(FMath::Atan2(Offset.Y, Offset.X)));
		Position.Value = FString::Printf(TEXT("%s  N %.1f  L %.1f m"), PhaseName(PositionPhase), Target.X, Target.Y);
		Position.Hint = FString::Printf(TEXT("desvio %.2f m para %03.0f° %s"), Offset.Size(), OffsetDir, Cardinal(OffsetDir));
	}

	const FHudRow Legend{ TEXT("Fases"), TEXT("ajustando > freando > segurando"), TEXT("mexe / solta / alvo gravado"), HintColor };

	return DrawSection(TEXT("PILOTO AUTOMÁTICO"), { Heading, Vertical, Position, Legend },
		Canvas->ClipX - Margin, Y, true, Frame.Accent, RightColumnWidth);
}

float AROVHUD::DrawEnvironment(const FHudFrame& Frame, float Y)
{
	const AROVPawn& ROV = *Frame.ROV;
	const FROVTelemetry& T = ROV.GetTelemetry();

	const FVector Current = ROV.GetCurrentVelocityMs();
	FHudRow CurrentRow{ TEXT("Corrente"), TEXT("nenhuma"), TEXT("CURRENT <nós> <graus>  no console TCP"), HintColor };
	if (!Current.IsNearlyZero())
	{
		// atan2(Y, X) devolve o ângulo do vetor: 0 = +X (Norte), 90 = +Y (Leste)
		const float TowardDeg = FRotator::ClampAxis(FMath::RadiansToDegrees(FMath::Atan2(Current.Y, Current.X)));
		CurrentRow.Value = FString::Printf(TEXT("%.2f nós  para %03.0f° %s"), Current.Size() * ROVUnits::KnotsPerMs, TowardDeg, Cardinal(TowardDeg));
		CurrentRow.Hint = TEXT("para onde a água vai");
		CurrentRow.ValueColor = WarnColor;
	}

	FHudRow SwellRow{ TEXT("Swell"), TEXT("nenhum"), TEXT("SWELL <altura_m> <período_s> <de_graus>"), HintColor };
	if (ROV.IsSwellOn())
	{
		const float FromDeg = ROV.GetSwellFromDeg();
		SwellRow.Value = FString::Printf(TEXT("%.1f m  %.0f s  de %03.0f° %s"),
			ROV.GetSwellHeightM(), ROV.GetSwellPeriodS(), FromDeg, Cardinal(FromDeg));
		// e^(-kz): quanto da onda da superfície ainda chega na profundidade do ROV
		SwellRow.Hint = FString::Printf(TEXT("aqui sobra %.0f%% do movimento  (λ %.0f m, de onde vem)"),
			ROV.GetSwellAttenuation(T.DepthM) * 100.f, ROV.GetSwellWavelengthM());
		SwellRow.ValueColor = WarnColor;
	}

	TArray<FHudRow> Rows = { CurrentRow, SwellRow };
	if (Frame.bSim)
	{
		Rows.Add({ TEXT("Submerso"), FString::Printf(TEXT("%.0f%%"), T.SubmergedFraction * 100.f), TEXT("parte do casco dentro d'água") });
		Rows.Add({ TEXT("Massa"),    FString::Printf(TEXT("%.0f kg"), T.MassKg), TEXT("Doc Ricketts (ficha da MBARI)") });
	}
	return DrawSection(TEXT("AMBIENTE"), Rows, Canvas->ClipX - Margin, Y, true, Frame.Accent, RightColumnWidth);
}

float AROVHUD::DrawSensors(const FHudFrame& Frame, float Y)
{
	// Observador: os sensores só rodam no servidor; não há o que mostrar aqui
	const UROVSensorEmulatorComponent* Sensors = Frame.bObserver ? nullptr : Frame.ROV->GetSensors();
	if (!Sensors)
	{
		return 0.f;
	}

	TArray<FHudRow> Rows;
	for (const FROVSensorOutput& Output : Sensors->GetOutputs())
	{
		FHudRow Row;
		switch (Output.Kind)
		{
		case EROVSensorKind::Gyro:      Row.Label = TEXT("Girobússola"); break;
		case EROVSensorKind::Attitude:  Row.Label = TEXT("Atitude"); break;
		case EROVSensorKind::Dvl:       Row.Label = TEXT("DVL"); break;
		case EROVSensorKind::Depth:     Row.Label = TEXT("Profundímetro"); break;
		case EROVSensorKind::Altimeter: Row.Label = TEXT("Altímetro"); break;
		}

		// Por onde sai, e se tem alguém do outro lado
		switch (Output.Transport)
		{
		case EROVSensorTransport::Udp:
			Row.Value = FString::Printf(TEXT("UDP %d  %.0f Hz"), Output.UdpPort, Output.RateHz);
			Row.ValueColor = GoodColor;
			break;
		case EROVSensorTransport::Tcp:
			Row.Value = FString::Printf(TEXT("TCP %d  %.0f Hz  (%d cliente%s)"), Sensors->GetTcpPort(), Output.RateHz,
				Sensors->GetTcpClientCount(), Sensors->GetTcpClientCount() == 1 ? TEXT("") : TEXT("s"));
			Row.ValueColor = Sensors->GetTcpClientCount() > 0 ? GoodColor : HintColor;
			break;
		case EROVSensorTransport::Serial:
			if (Sensors->IsSerialOpen())
			{
				Row.Value = FString::Printf(TEXT("%s  %.0f Hz"), *Sensors->GetSerialPortName(), Output.RateHz);
				Row.ValueColor = GoodColor;
			}
			else if (Output.UdpPort > 0)
			{
				// A COM não existe: está saindo pela porta UDP reserva
				Row.Value = FString::Printf(TEXT("%s ausente > UDP %d  %.0f Hz"), *Sensors->GetSerialPortName(), Output.UdpPort, Output.RateHz);
				Row.ValueColor = WarnColor;
			}
			else
			{
				Row.Value = FString::Printf(TEXT("%s ausente  (sem envio)"), *Sensors->GetSerialPortName());
				Row.ValueColor = WarnColor;
			}
			break;
		}
		if (!Output.bEnabled)
		{
			Row.Value = TEXT("desligado");
			Row.ValueColor = HintColor;
		}

		Row.Hint = Output.LastSentence.IsEmpty() ? FString(TEXT("(nada enviado)")) : Output.LastSentence;
		Rows.Add(Row);
	}
	return DrawSection(TEXT("SENSORES  (saída NMEA: última frase enviada)"), Rows, Canvas->ClipX - Margin, Y, true, Frame.Accent, RightColumnWidth);
}

void AROVHUD::DrawHelp(const FHudFrame& Frame)
{
	static const TArray<FString> PilotHelp = {
		TEXT("TECLADO   W/S frente/ré   A/D lateral   E/Q sobe/desce   setas giram   mouse olha   roda zoom"),
		TEXT("          C câmera   M modo   L luzes   T telemetria   H auto rumo   J auto prof.   K auto alt.   P auto posição   segurar R reset"),
		TEXT("GAMEPAD   stick esq. sobe/gira   stick dir. anda/lateral   D-pad câmera   RB/LB zoom   Y câmera   X luzes"),
		TEXT("          Menu modo   View telemetria   L3 auto rumo   R3 auto prof.   segurar B reset"),
	};
	// Observador não pilota: mostra só os controles de câmera dele
	static const TArray<FString> ObserverHelp = {
		TEXT("OBSERVADOR   mouse / stick dir. orbitam   roda zoom   C / Y troca câmera livre <> câmera do ROV"),
	};
	const TArray<FString>& Help = Frame.bObserver ? ObserverHelp : PilotHelp;
	DrawPanel(Help, Margin, Canvas->ClipY - (Help.Num() * LineHeight + 2.f * Padding) - Margin, HintColor);
}

void AROVHUD::DrawCockpitReticle()
{
	const float CX = Canvas->ClipX * 0.5f;
	const float CY = Canvas->ClipY * 0.5f;
	const FLinearColor Reticle(0.4f, 1.f, 1.f, 0.7f);
	DrawLine(CX - 20.f, CY, CX - 6.f, CY, Reticle, 1.5f);
	DrawLine(CX + 6.f, CY, CX + 20.f, CY, Reticle, 1.5f);
	DrawLine(CX, CY - 20.f, CX, CY - 6.f, Reticle, 1.5f);
	DrawLine(CX, CY + 6.f, CX, CY + 20.f, Reticle, 1.5f);
}

// =============================================================================
// Blocos de desenho
// =============================================================================

float AROVHUD::DrawSection(const FString& Title, const TArray<FHudRow>& Rows, float X, float Y, bool bAlignRight, const FLinearColor& Accent, float MinWidth)
{
	UFont* Font = GEngine->GetSmallFont();

	// Mede as três colunas para alinhar todas as linhas
	float LabelW = 0.f, ValueW = 0.f, HintW = 0.f, TitleW = 0.f, H = 0.f;
	GetTextSize(Title, TitleW, H, Font);
	for (const FHudRow& Row : Rows)
	{
		float W = 0.f;
		GetTextSize(Row.Label, W, H, Font); LabelW = FMath::Max(LabelW, W);
		GetTextSize(Row.Value, W, H, Font); ValueW = FMath::Max(ValueW, W);
		GetTextSize(Row.Hint, W, H, Font);  HintW = FMath::Max(HintW, W);
	}

	const float ContentW = FMath::Max(TitleW, LabelW + ColumnGap + ValueW + ColumnGap + HintW);
	const float Width = FMath::Max(MinWidth, ContentW + 2.f * Padding);
	const float Height = 2.f * Padding + LineHeight * (Rows.Num() + 1) + 4.f;
	const float Left = bAlignRight ? X - Width : X;

	DrawRect(PanelColor, Left, Y, Width, Height);
	DrawRect(Accent, Left, Y, 3.f, Height); // faixa colorida: identifica a seção de longe
	DrawText(Title, Accent, Left + Padding, Y + Padding, Font);

	const float ValueX = Left + Padding + LabelW + ColumnGap;
	const float HintX = ValueX + ValueW + ColumnGap;
	float RowY = Y + Padding + LineHeight + 4.f;
	for (const FHudRow& Row : Rows)
	{
		DrawText(Row.Label, LabelColor, Left + Padding, RowY, Font);
		DrawText(Row.Value, Row.ValueColor, ValueX, RowY, Font);
		DrawText(Row.Hint, HintColor, HintX, RowY, Font);
		RowY += LineHeight;
	}
	return Height;
}

float AROVHUD::DrawBars(const FString& Title, const FString& Subtitle, const TArray<FHudBar>& Bars, float RightEdge, float Y, const FLinearColor& Accent)
{
	UFont* Font = GEngine->GetSmallFont();

	constexpr float LabelW = 120.f;
	constexpr float BarW = 340.f;   // metade para cada lado do zero
	constexpr float BarH = 9.f;
	constexpr float ValueW = 50.f;
	const float Width = 2.f * Padding + LabelW + BarW + 10.f + ValueW; // = 540, a largura da coluna direita
	const float Height = 2.f * Padding + LineHeight * (Bars.Num() + 2) + 4.f;
	const float Left = RightEdge - Width;

	DrawRect(PanelColor, Left, Y, Width, Height);
	DrawRect(Accent, Left, Y, 3.f, Height);
	DrawText(Title, Accent, Left + Padding, Y + Padding, Font);
	DrawText(Subtitle, HintColor, Left + Padding, Y + Padding + LineHeight, Font);

	const float BarLeft = Left + Padding + LabelW;
	const float Center = BarLeft + BarW * 0.5f;
	float RowY = Y + Padding + 2.f * LineHeight + 4.f;
	for (const FHudBar& Bar : Bars)
	{
		const float Fraction = FMath::Clamp(Bar.Percent / 100.f, -1.f, 1.f);
		const float BarY = RowY + (LineHeight - BarH) * 0.5f - 1.f;

		DrawText(Bar.Label, LabelColor, Left + Padding, RowY, Font);
		DrawRect(FLinearColor(1.f, 1.f, 1.f, 0.08f), BarLeft, BarY, BarW, BarH);        // trilho
		const float FillW = FMath::Abs(Fraction) * BarW * 0.5f;
		DrawRect(Fraction >= 0.f ? GoodColor : WarnColor, Fraction >= 0.f ? Center : Center - FillW, BarY, FillW, BarH);
		DrawRect(FLinearColor(1.f, 1.f, 1.f, 0.6f), Center - 0.5f, BarY - 2.f, 1.f, BarH + 4.f); // marca do zero
		DrawText(FString::Printf(TEXT("%+4.0f%%"), Bar.Percent), FLinearColor::White, BarLeft + BarW + 10.f, RowY, Font);
		RowY += LineHeight;
	}
	return Height;
}

float AROVHUD::DrawStatusBar(const TArray<TPair<FString, FString>>& Items, float X, float Y, const FLinearColor& Accent)
{
	UFont* Font = GEngine->GetSmallFont();
	constexpr float ItemGap = 26.f;

	float TotalW = 0.f, W = 0.f, H = 0.f;
	for (const TPair<FString, FString>& Item : Items)
	{
		GetTextSize(Item.Key + TEXT("  ") + Item.Value, W, H, Font);
		TotalW += W + ItemGap;
	}
	const float Height = LineHeight + 2.f * 7.f;
	DrawRect(PanelColor, X, Y, TotalW - ItemGap + 2.f * Padding, Height);

	float CursorX = X + Padding;
	for (const TPair<FString, FString>& Item : Items)
	{
		DrawText(Item.Key, HintColor, CursorX, Y + 7.f, Font);
		GetTextSize(Item.Key + TEXT("  "), W, H, Font);
		DrawText(Item.Value, Accent, CursorX + W, Y + 7.f, Font);
		GetTextSize(Item.Key + TEXT("  ") + Item.Value, W, H, Font);
		CursorX += W + ItemGap;
	}
	return Height;
}

void AROVHUD::DrawPanel(const TArray<FString>& Lines, float X, float Y, const FLinearColor& TextColor)
{
	UFont* Font = GEngine->GetSmallFont();

	float MaxWidth = 0.f;
	for (const FString& Line : Lines)
	{
		float W = 0.f, H = 0.f;
		GetTextSize(Line, W, H, Font);
		MaxWidth = FMath::Max(MaxWidth, W);
	}

	DrawRect(PanelColor, X, Y, MaxWidth + 2.f * Padding, Lines.Num() * LineHeight + 2.f * Padding);
	for (int32 i = 0; i < Lines.Num(); ++i)
	{
		DrawText(Lines[i], TextColor, X + Padding, Y + Padding + i * LineHeight, Font);
	}
}
