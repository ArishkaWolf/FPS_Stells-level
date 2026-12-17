#include "StealthHUD.h"

#include "Components/AudioComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "EngineFontServices.h"
#include "EngineUtils.h"
#include "Fonts/FontMeasure.h"
#include "SoundHearingNPC.h"
#include "SoundRayEmitterComponent.h"
#include "StealthAIController.h"
#include "StealthCharacter.h"
#include "StealthDoor.h"
#include "StealthExitZone.h"
#include "StealthGameMode.h"
#include "StealthObjective.h"
#include "StealthKeycard.h"
#include "StealthPlayerController.h"
#include "StealthSupplyPickup.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
const FLinearColor Panel(0.016f, 0.023f, 0.028f, 0.96f);
const FLinearColor Track(0.13f, 0.18f, 0.20f, 1.0f);
const FLinearColor Muted(0.68f, 0.75f, 0.78f, 1.0f);
const FLinearColor Ink(0.95f, 0.97f, 0.96f, 1.0f);
const FLinearColor Mint(0.42f, 0.93f, 0.75f, 1.0f);
const FLinearColor Amber(1.0f, 0.76f, 0.32f, 1.0f);
const FLinearColor Red(1.0f, 0.36f, 0.32f, 1.0f);
const FLinearColor NoiseBlue(0.53f, 0.81f, 1.0f);
const FLinearColor SearchOrange(1.0f, 0.60f, 0.25f);
const FLinearColor Backdrop(0.015f, 0.023f, 0.03f, 0.68f);
const FLinearColor AidColor(0.66f, 0.94f, 0.82f);
const FName RestartHitBox(TEXT("RestartMission"));
const FName Bold(TEXT("Bold"));
const FName Regular(TEXT("Regular"));

struct FStealthCanvas
{
	explicit FStealthCanvas(AHUD& InHUD, UCanvas& Canvas)
		: HUD(InHUD), Surface(Canvas),
		  Scale(FMath::Min(Canvas.ClipX / 960.0f, Canvas.ClipY / 540.0f)),
		  Size(Canvas.ClipX / Scale, Canvas.ClipY / Scale) {}

	AHUD& HUD;
	UCanvas& Surface;
	float Scale;
	FVector2D Size;

	void Box(const FLinearColor& Color, FVector2D At, FVector2D Extent) const
	{
		HUD.DrawRect(Color, At.X * Scale, At.Y * Scale, Extent.X * Scale, Extent.Y * Scale);
	}

	FSlateFontInfo Font(float FontScale, FName Typeface) const
	{
		const float RasterSize = 11.0f * FontScale * Scale / Surface.Canvas->GetDPIScale();
		return FSlateFontInfo(GEngine->GetMediumFont(), FMath::Max(7, FMath::RoundToInt(RasterSize)), Typeface);
	}

	FVector2D Measure(const FString& Value, float FontScale, FName Typeface = Regular) const
	{
		return FEngineFontServices::Get().GetFontMeasure()->Measure(
			Value, Font(FontScale, Typeface), Surface.Canvas->GetDPIScale()) / Scale;
	}

	void Text(const FString& Value, FVector2D At, const FLinearColor& Color = Ink, float FontScale = 1.0f,
		FName Typeface = Regular, bool bShadow = true) const
	{
		const FVector2D Pixel = At * Scale;
		FCanvasTextStringViewItem Item(FVector2D(FMath::RoundToDouble(Pixel.X), FMath::RoundToDouble(Pixel.Y)),
			Value, Font(FontScale, Typeface), Color);
		if (bShadow) { Item.EnableShadow(FLinearColor(0, 0, 0, 0.8f), FVector2D(Scale, Scale)); }
		Surface.DrawItem(Item);
	}

	void Right(const FString& Value, FVector2D At, const FLinearColor& Color = Ink, float FontScale = 1.0f,
		FName Typeface = Regular) const
	{
		Text(Value, At - FVector2D(Measure(Value, FontScale, Typeface).X, 0), Color, FontScale, Typeface);
	}

	void Center(const FString& Value, FVector2D At, const FLinearColor& Color = Ink, float FontScale = 1.0f,
		FName Typeface = Regular, bool bShadow = true) const
	{
		Text(Value, At - Measure(Value, FontScale, Typeface) * 0.5, Color, FontScale, Typeface, bShadow);
	}

	TArray<FString> Wrap(const FString& Value, float MaxWidth, float FontScale, FName Typeface = Regular) const
	{
		TArray<FString> Lines;
		FString Line;
		TArray<FString> Words;
		Value.ParseIntoArray(Words, TEXT(" "), true);
		for (const FString& Word : Words)
		{
			const FString Candidate = Line.IsEmpty() ? Word : Line + TEXT(" ") + Word;
			if (!Line.IsEmpty() && Measure(Candidate, FontScale, Typeface).X > MaxWidth)
			{
				Lines.Add(Line);
				Line = Word;
			}
			else
			{
				Line = Candidate;
			}
		}
		if (!Line.IsEmpty()) { Lines.Add(Line); }
		return Lines;
	}

	void Bar(FVector2D At, FVector2D Extent, float Fraction, const FLinearColor& Color) const
	{
		Box(Track, At, Extent);
		Extent.X *= FMath::Clamp(Fraction, 0.0f, 1.0f);
		if (Extent.X > 0.0) { Box(Color, At, Extent); }
	}

	void Line(FVector2D From, FVector2D To, const FLinearColor& Color, float Thickness = 1.0f) const
	{
		HUD.DrawLine(From.X * Scale, From.Y * Scale, To.X * Scale, To.Y * Scale, Color, Thickness * Scale);
	}

	void Triangle(FVector2D A, FVector2D B, FVector2D C, FLinearColor Color) const
	{
		FCanvasTriangleItem Item(A * Scale, B * Scale, C * Scale, GWhiteTexture);
		Item.SetColor(Color);
		Item.BlendMode = SE_BLEND_Translucent;
		Surface.DrawItem(Item);
	}
};

void DrawSupplyIcon(const FStealthCanvas& UI, FVector2D At, bool bMedkit, const FLinearColor& Color)
{
	if (bMedkit)
	{
		UI.Box(Color, At - FVector2D(6, 1.5), FVector2D(12, 3));
		UI.Box(Color, At - FVector2D(1.5, 6), FVector2D(3, 12));
	}
	else
	{
		for (const double X : {-4.0, 0.0, 4.0})
		{
			UI.Box(Color, At + FVector2D(X - 1, -3), FVector2D(2, 7));
			UI.Box(Color, At + FVector2D(X - 0.5, -5), FVector2D(1, 2));
		}
	}
}

void DrawWave(const FStealthCanvas& UI, FVector2D Center, FLinearColor Color)
{
	constexpr float Heights[] = {4, 9, 14, 7, 4};
	for (int32 I = 0; I < UE_ARRAY_COUNT(Heights); ++I)
	{
		UI.Box(Color, Center + FVector2D((I - 2) * 3 - 1, -Heights[I] * .5), {2, Heights[I]});
	}
}

void DrawActionLoudness(const FStealthCanvas& UI, FVector2D At, float Strength)
{
	if (Strength <= .01f) { return; }
	// A soft step should still light a segment, with headroom up to a loud impact.
	const float Segments = 9.f * FMath::Pow(FMath::Min(Strength / 1.85f, 1.f), .72f);
	const float Fade = FMath::SmoothStep(.01f, .09f, Strength);
	UI.Box(Backdrop.CopyWithNewOpacity(Backdrop.A * Fade), At, {86, 26});
	DrawWave(UI, At + FVector2D(14, 13), Ink.CopyWithNewOpacity(Fade));
	for (int32 I = 0; I < 9; ++I)
	{
		const float Height = 6.f + I * 1.25f;
		const FVector2D Bar = At + FVector2D(27 + I * 6, 13 - Height * .5f);
		const auto& Color = I < 5 ? Mint : I < 8 ? Amber : Red;
		UI.Box(Track.CopyWithNewOpacity(Fade), Bar, {4, Height});
		const float Fill = FMath::Clamp(Segments - I, 0.f, 1.f);
		if (Fill > 0) { UI.Box(Color.CopyWithNewOpacity(Fade * Fill), Bar, {4, Height}); }
	}
}

void DrawCompass(const FStealthCanvas& UI, float Yaw)
{
	const FVector2D At(UI.Size.X * 0.5, 26);
	UI.Box(Backdrop, At - FVector2D(109, 9), FVector2D(218, 28));
	const TCHAR* Directions[] = {TEXT("В"), TEXT("СВ"), TEXT("С"), TEXT("СЗ"), TEXT("З"), TEXT("ЮЗ"), TEXT("Ю"), TEXT("ЮВ")};
	const int32 FirstTick = FMath::FloorToInt(Yaw / 15.0f) - 4;
	for (int32 Tick = FirstTick; Tick <= FirstTick + 9; ++Tick)
	{
		const float Offset = (Tick * 15.0f - Yaw) * 1.8f;
		if (FMath::Abs(Offset) >= 101.0f) { continue; }
		const bool bCardinal = Tick % 3 == 0;
		UI.Line(At + FVector2D(Offset, 6), At + FVector2D(Offset, bCardinal ? 12 : 10), bCardinal ? Ink : Muted);
		if (bCardinal)
		{
			UI.Center(Directions[((Tick / 3) % 8 + 8) % 8], At + FVector2D(Offset, -1), Ink, 0.80f, Bold);
		}
	}
	UI.Box(Ink, At + FVector2D(-1, 15), FVector2D(2, 3));
}

const TCHAR* StageCaption(EStealthMissionStage Stage)
{
	switch (Stage)
	{
	case EStealthMissionStage::SafeZone: return TEXT("БЕЗОПАСНАЯ ЗОНА");
	case EStealthMissionStage::Evade: return TEXT("ОТРЫВ ОТ ПОГОНИ");
	case EStealthMissionStage::Extraction: return TEXT("ЭВАКУАЦИЯ");
	default: return TEXT("ПРОНИКНОВЕНИЕ");
	}
}

void DrawLaunchMenu(AStealthHUD& HUD, const AStealthPlayerController& Controller, const FStealthCanvas& UI)
{
	UI.Box(FLinearColor(0.008f, 0.014f, 0.02f, 0.82f), FVector2D::ZeroVector, UI.Size);
	const FVector2D Center = UI.Size * 0.5;
	if (Controller.IsSettingsMenuOpen())
	{
		const float SettingsWidth = FMath::Min(900.0f, UI.Size.X - 48.0f);
		const FVector2D SettingsAt(Center.X - SettingsWidth * 0.5f, Center.Y - 260.0f);
		UI.Box(Panel, SettingsAt, FVector2D(SettingsWidth, 520));
		UI.Box(Mint, SettingsAt, FVector2D(3, 520));
		UI.Text(TEXT("FPS / STEALTH"), SettingsAt + FVector2D(30, 24), Mint, 1.15f, Bold);
		UI.Text(TEXT("ИССЛЕДОВАТЕЛЬСКИЙ КОМПЛЕКС"), SettingsAt + FVector2D(30, 55), Muted, 0.8f, Bold);
		UI.Line(SettingsAt + FVector2D(30, 87), SettingsAt + FVector2D(SettingsWidth - 30, 87), Track, 1.4f);
		UI.Text(TEXT("НАСТРОЙКИ"), SettingsAt + FVector2D(30, 108), Ink, 0.95f, Bold);

		auto Slider = [&](const TCHAR* Label, float Value, float Minimum, float Maximum, float RowY)
		{
			UI.Text(Label, SettingsAt + FVector2D(30, RowY), Ink, 0.88f, Bold);
			UI.Right(FString::Printf(TEXT("%.1f"), Value), SettingsAt + FVector2D(SettingsWidth - 30, RowY), Mint, 0.9f, Bold);
			const FVector2D TrackAt(SettingsAt.X + 30, SettingsAt.Y + RowY + 34);
			const FVector2D TrackSize(SettingsWidth - 60, 8);
			const float Fraction = FMath::Clamp((Value - Minimum) / (Maximum - Minimum), 0.0f, 1.0f);
			UI.Box(Track, TrackAt, TrackSize);
			UI.Box(Mint, TrackAt, FVector2D(TrackSize.X * Fraction, TrackSize.Y));
			const FVector2D Knob(TrackAt.X + TrackSize.X * Fraction - 6, TrackAt.Y - 8);
			UI.Box(Ink, Knob, FVector2D(12, 24));
		};
		Slider(TEXT("ЧУВСТВИТЕЛЬНОСТЬ"), Controller.GetMouseSensitivity(), 0.1f, 3.0f, 135);
		Slider(TEXT("ЧУВСТВИТЕЛЬНОСТЬ ПРИЦЕЛА"), Controller.GetAimSensitivityMultiplier(), 0.2f, 1.5f, 237);

		UI.Text(TEXT("СЛОЖНОСТЬ"), SettingsAt + FVector2D(30, 330), Ink, 0.88f, Bold);
		const float DifficultyY = SettingsAt.Y + 356;
		const float ButtonGap = 14.0f;
		const float DifficultyGap = 10.0f;
		const float DifficultyWidth = (SettingsWidth - 60.0f - DifficultyGap * 2.0f) / 3.0f;
		auto DifficultyButton = [&](const TCHAR* Label, float X, FName Name, bool bSelected)
		{
			const FVector2D At(X, DifficultyY);
			const FVector2D Extent(DifficultyWidth, 44);
			UI.Box(bSelected ? FLinearColor(0.09f, 0.26f, 0.23f, 0.96f) : Track, At, Extent);
			UI.Box(bSelected ? Mint : FLinearColor(0.22f, 0.33f, 0.35f), At, FVector2D(3, Extent.Y));
			UI.Center(Label, At + Extent * 0.5, Ink, 0.82f, Bold);
			HUD.AddHitBox(At * UI.Scale, Extent * UI.Scale, Name, true);
		};
		const EStealthDifficulty Difficulty = Controller.GetDifficulty();
		DifficultyButton(TEXT("НОВОБРАНЕЦ"), SettingsAt.X + 30, TEXT("MenuDifficultyRecruit"), Difficulty == EStealthDifficulty::Recruit);
		DifficultyButton(TEXT("РЯДОВОЙ"), SettingsAt.X + 30 + DifficultyWidth + DifficultyGap,
			TEXT("MenuDifficultyPrivate"), Difficulty == EStealthDifficulty::Private);
		DifficultyButton(TEXT("ВЕТЕРАН"), SettingsAt.X + 30 + 2 * (DifficultyWidth + DifficultyGap),
			TEXT("MenuDifficultyVeteran"), Difficulty == EStealthDifficulty::Veteran);

		const float ActionY = SettingsAt.Y + 438;
		const float ActionWidth = (SettingsWidth - 60.0f - ButtonGap) * 0.5f;
		auto SettingsButton = [&](const TCHAR* Label, float X, FName Name)
		{
			const FVector2D At(X, ActionY);
			const FVector2D Extent(ActionWidth, 48);
			UI.Box(Track, At, Extent);
			UI.Box(FLinearColor(0.22f, 0.33f, 0.35f), At, FVector2D(3, Extent.Y));
			UI.Center(Label, At + Extent * 0.5, Ink, 0.82f, Bold);
			HUD.AddHitBox(At * UI.Scale, Extent * UI.Scale, Name, true);
		};
		SettingsButton(Controller.IsFullscreenEnabled() ? TEXT("ПОЛНЫЙ ЭКРАН: ВКЛ") : TEXT("ПОЛНЫЙ ЭКРАН: ВЫКЛ"),
			SettingsAt.X + 30, TEXT("MenuFullscreen"));
		SettingsButton(TEXT("НАЗАД"), SettingsAt.X + 30 + ActionWidth + ButtonGap, TEXT("MenuBack"));
		return;
	}
	const float PanelWidth = FMath::Min(500.0, UI.Size.X - 36.0);
	const FVector2D PanelAt(Center.X - PanelWidth * 0.5, Center.Y - 260.0);
	UI.Box(Panel, PanelAt, FVector2D(PanelWidth, 520));
	UI.Box(Mint, PanelAt, FVector2D(3, 520));
	UI.Text(TEXT("FPS / STEALTH"), PanelAt + FVector2D(30, 27), Mint, 1.2f, Bold);
	UI.Text(TEXT("ИССЛЕДОВАТЕЛЬСКИЙ КОМПЛЕКС"), PanelAt + FVector2D(30, 59), Muted, 0.82f, Bold);
	UI.Line(PanelAt + FVector2D(30, 91), PanelAt + FVector2D(PanelWidth - 30, 91), Track, 1.4f);
	auto Button = [&](const TCHAR* Label, float Y, const FName Name, bool bPrimary = false)
	{
		const FVector2D At(PanelAt.X + 30, PanelAt.Y + Y);
		const FVector2D Extent(PanelWidth - 60, 42);
		UI.Box(bPrimary ? FLinearColor(0.09f, 0.26f, 0.23f, 0.96f) : Track, At, Extent);
		UI.Box(bPrimary ? Mint : FLinearColor(0.22f, 0.33f, 0.35f), At, FVector2D(3, Extent.Y));
		UI.Center(Label, At + Extent * 0.5, Ink, 0.96f, Bold);
		HUD.AddHitBox(At * UI.Scale, Extent * UI.Scale, Name, true);
	};
	UI.Text(TEXT("Войдите в комплекс и выполните задание."), PanelAt + FVector2D(30, 112), Muted, 0.86f);
	Button(TEXT("НАЧАТЬ ИГРУ"), 158, TEXT("MenuPlay"), true);
	Button(TEXT("НАСТРОЙКИ"), 218, TEXT("MenuSettings"));
	UI.Center(TEXT("Esc — продолжить игру"), PanelAt + FVector2D(PanelWidth * 0.5f, 347), Muted, 0.72f);
}
}

AStealthHUD::AStealthHUD()
{
	static ConstructorHelpers::FObjectFinder<UTexture2D> FloorPlan(TEXT("/Game/Laboratory/Textures/T_FloorPlan.T_FloorPlan"));
	LaboratoryFloorPlan = FloorPlan.Object;
}

void AStealthHUD::SetGuardVoice(UAudioComponent* Audio)
{
	GuardVoice = Audio;
}

bool AStealthHUD::ShowGuardSubtitle(const FText& Subtitle, float Duration, bool bUrgent)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (SubtitleUntil > Now && (!bUrgent || bUrgentSubtitle)) { return false; }
	if (GuardVoice.IsValid()) { GuardVoice->FadeOut(.08f, 0.f); }
	GuardVoice.Reset();
	GuardSubtitle = Subtitle;
	SubtitleUntil = Now + Duration;
	bUrgentSubtitle = bUrgent;
	return true;
}

FText AStealthHUD::GetGuardSubtitle() const
{
	return GetWorld()->GetTimeSeconds() < SubtitleUntil ? GuardSubtitle : FText::GetEmpty();
}

void AStealthHUD::DrawHUD()
{
	Super::DrawHUD();
#if WITH_DEV_AUTOMATION_TESTS
	DrawnGuardMarkers.Reset();
	DrawnThreatDirections.Reset();
	DrawnLoudness = 0.f;
#endif
	if (!Canvas || Canvas->ClipX <= 0.0f || Canvas->ClipY <= 0.0f)
	{
		return;
	}

	const AStealthGameMode* Mission = GetWorld()->GetAuthGameMode<AStealthGameMode>();
	const FStealthCanvas UI(*this, *Canvas);
	const AStealthPlayerController* Controller = Cast<AStealthPlayerController>(GetOwningPlayerController());
	if (Controller && Controller->IsMainMenuOpen())
	{
		DrawLaunchMenu(*this, *Controller, UI);
		return;
	}
	if (Mission && Mission->GetMissionState() != EStealthMissionState::Playing)
	{
		if (Mission->IsMissionResultReady()) { DrawMissionResult(*Mission); }
		return;
	}

	const AStealthCharacter* Character = Cast<AStealthCharacter>(GetOwningPawn());
	if (Mission && Character && Controller && Controller->IsMapOpen())
	{
		DrawTacticalMap(*Mission, *Character);
		return;
	}
	if (Character && Character->GetHitFeedback() > 0.0f)
	{
		const float Strength = Character->GetHitFeedback();
		UI.Box(FLinearColor(0.55f, 0.04f, 0.03f, 0.14f * Strength), FVector2D::ZeroVector, UI.Size);
	}
	if (Character && Character->IsHiding())
	{
		const float W = UI.Size.X, H = UI.Size.Y;
		UI.Box(FLinearColor(0,0,0,.96f), FVector2D::ZeroVector, FVector2D(W*.31f,H));
		UI.Box(FLinearColor(0,0,0,.96f), FVector2D(W*.69f,0), FVector2D(W*.31f,H));
		UI.Box(FLinearColor(0,0,0,.85f), FVector2D(W*.31f,0), FVector2D(W*.38f,H*.27f));
		UI.Box(FLinearColor(0,0,0,.85f), FVector2D(W*.31f,H*.73f), FVector2D(W*.38f,H*.27f));
	}
	const FVector2D Center = UI.Size * 0.5;
	constexpr float Margin = 22.0f;
	if (Character) { DrawCompass(UI, Character->GetViewRotation().Yaw); }
	if (Mission)
	{
		const EStealthMissionStage Stage = Mission->GetMissionStage();
		const FLinearColor StageColor = Stage == EStealthMissionStage::Evade ? Red : Mint;
		const FVector2D Objective(Margin, Margin);
		const FString Task = Mission->GetObjectiveText();
		const FString Caption = Mission->HasExtendedObjectives()
			? FString::Printf(TEXT("ЭТАП %d/5  •  %s"), 1 + int32(Mission->GetMissionStep()), StageCaption(Stage))
			: StageCaption(Stage);
		const float Width = FMath::Min(525.f, float(Center.X) - Margin - 121.f);
		const TArray<FString> TaskLines = UI.Wrap(Task, Width - 20.0f, 0.94f);
		const float LineHeight = 17.0f;
		const float PanelHeight = 21.0f + TaskLines.Num() * LineHeight + 21.0f;
		UI.Box(Backdrop, Objective, FVector2D(Width, PanelHeight));
		UI.Box(StageColor, Objective, FVector2D(2, PanelHeight));
		UI.Text(Caption, Objective + FVector2D(10, 4), StageColor, 0.76f, Bold);
		for (int32 Line = 0; Line < TaskLines.Num(); ++Line)
		{
			UI.Text(TaskLines[Line], Objective + FVector2D(10, 20.0f + Line * LineHeight), Ink, 0.94f);
		}
		UI.Text(TEXT("[M] Карта   [F2] Чувствительность   [Esc] Меню"), Objective + FVector2D(10, 21.0f + TaskLines.Num() * LineHeight), Muted, 0.76f);

		if (Character && (!Controller || !Controller->IsSensitivityPanelOpen()))
		{
			DrawGuardIndicators(*Character, Stage == EStealthMissionStage::Evade);
		}
		if (const auto* Facility = Cast<AStealthLaboratoryGameMode>(Mission);
			Facility && Facility->IsSecurityAnnouncementActive())
		{
			const FVector2D At = Objective + FVector2D(0, PanelHeight + 6);
			UI.Box(Panel, At, {Width, 44});
			UI.Box(Amber, At, {2, 44});
			UI.Text(TEXT("НЕСАНКЦИОНИРОВАННЫЙ ДОСТУП К АРХИВУ"), At + FVector2D(10, 5), Amber, .8f, Bold);
			UI.Text(TEXT("Охране проверить помещения."), At + FVector2D(10, 22), Ink, .94f);
		}
	}

	if (!Character) { return; }

	if (Controller && Controller->IsSensitivityPanelOpen())
	{
		const FVector2D PanelAt(UI.Size.X * 0.5f - 190.0f, UI.Size.Y * 0.5f - 75.0f);
		UI.Box(Backdrop, PanelAt, FVector2D(380, 150));
		UI.Text(TEXT("ЧУВСТВИТЕЛЬНОСТЬ МЫШИ"), PanelAt + FVector2D(16, 14), Mint, 0.92f, Bold);
		UI.Text(FString::Printf(TEXT("Чувствительность  %.1f   [-] / [+]"), Controller->GetMouseSensitivity()), PanelAt + FVector2D(16, 48), Ink);
	UI.Text(FString::Printf(TEXT("Чувствительность прицела  x%.1f   [[] / []]"), Controller->GetAimSensitivityMultiplier()), PanelAt + FVector2D(16, 74), Ink);
		UI.Text(TEXT("Обычный обзор: 1.0. Коэффициент прицела умножает чувствительность обзора."), PanelAt + FVector2D(16, 103), Muted, 0.72f);
		UI.Text(TEXT("F2 — закрыть. Значения сохраняются автоматически."), PanelAt + FVector2D(16, 124), Muted, 0.72f);
	}

	const FString AccessWarning = Character->GetAccessWarning().ToString();
	const FString Interaction = Character->GetInteractionPrompt().ToString();
	const bool bAccessDenied = !AccessWarning.IsEmpty() || Interaction == AStealthDoor::AccessDeniedText().ToString();
	const FString Prompt = AccessWarning.IsEmpty() ? Interaction : AccessWarning;
	const FLinearColor Dot = Prompt.IsEmpty()
		? FLinearColor(1.0f, 1.0f, 1.0f, FMath::Lerp(1.0f, 0.55f, Character->GetAimAlpha())) : Mint;
	UI.Box(FLinearColor(0, 0, 0, 0.8f), Center - FVector2D(3, 3), FVector2D(6, 6));
	UI.Box(Dot, Center - FVector2D(1.5, 1.5), FVector2D(3, 3));
	if (const float Alpha = Character->GetHitConfirmAlpha(); Alpha > 0.0f)
	{
		const FLinearColor Confirm(Ink.R, Ink.G, Ink.B, Alpha);
		for (const FVector2D Arm : {FVector2D(-1, -1), FVector2D(1, -1), FVector2D(-1, 1), FVector2D(1, 1)})
		{
			UI.Line(Center + Arm * 5.0, Center + Arm * 9.0, Confirm, 1.4f);
		}
	}
	if (!Prompt.IsEmpty())
	{
		const float PromptWidth = FMath::Min<float>(UI.Size.X - 2 * Margin, UI.Measure(Prompt, 1.0f).X + 74.0f);
		const FVector2D At(Center.X - PromptWidth * 0.5f, Center.Y + 23);
		UI.Box(Panel, At, FVector2D(PromptWidth, 34));
		UI.Box(bAccessDenied ? Red : Mint, At + FVector2D(5, 5), FVector2D(43, 24));
		UI.Center(bAccessDenied ? TEXT("!") : TEXT("E / A"), At + FVector2D(26.5, 17), Panel, 0.8f);
		const float TextScale = FMath::Min(1.0f, (PromptWidth - 65.0f) / FMath::Max(1.0, UI.Measure(Prompt, 1.0f).X));
		UI.Text(Prompt, At + FVector2D(57, 17 - UI.Measure(Prompt, TextScale).Y * 0.5), Ink, TextScale);
	}

	const float FootY = UI.Size.Y - Margin;
	const FString Subtitle = GetGuardSubtitle().ToString();
	if (!Subtitle.IsEmpty())
	{
		const FString Label = TEXT("ОХРАНА   •   ") + Subtitle;
		const float Width = FMath::Min(float(UI.Size.X) - 48.f, float(UI.Measure(Label, .95f).X) + 32.f);
		const float Scale = FMath::Min(.95f, float((Width - 24.f) / UI.Measure(Label, 1.f).X));
		const FVector2D At(Center.X - Width * .5f, FootY - 103);
		UI.Box(Panel, At, FVector2D(Width, 32));
		UI.Box(bUrgentSubtitle ? Amber : Mint, At, FVector2D(3, 32));
		UI.Center(Label, At + FVector2D(Width * .5f, 16), Ink, Scale);
	}
	const FVector2D Vitals(Margin, FootY - 26);
	UI.Box(Backdrop, Vitals, FVector2D(128, 26));
	const float Health = Character->GetHealthFraction();
	DrawSupplyIcon(UI, Vitals + FVector2D(14, 13), true, Health > 0.3f ? Ink : Red);
	UI.Bar(Vitals + FVector2D(27, 11), FVector2D(90, 4), Health, Health > 0.3f ? Ink : Red);
	if (const auto* Emitter = Character->GetSoundEmitter())
	{
		const float Loudness = Emitter->GetActionLoudness();
		DrawActionLoudness(UI, Vitals + FVector2D(134, 0), Loudness);
#if WITH_DEV_AUTOMATION_TESTS
		DrawnLoudness = Loudness;
#endif
	}

	const FVector2D Inventory(UI.Size.X - Margin - 143, FootY - 54);
	UI.Box(Backdrop, Inventory, FVector2D(143, 54));
	DrawSupplyIcon(UI, Inventory + FVector2D(16, 19), false, Muted);
	UI.Right(FString::FromInt(Character->GetAmmoInMagazine()), Inventory + FVector2D(90, 2),
		Character->GetAmmoInMagazine() == 0 ? Amber : Ink, 2.05f, Bold);
	UI.Text(TEXT("/"), Inventory + FVector2D(94, 12), Muted, 0.9f);
	UI.Text(FString::FromInt(Character->GetReserveAmmo()), Inventory + FVector2D(105, 12), Muted, 1.1f);
	UI.Right(FString::Printf(TEXT("[Q] Приманка  %d"), Character->GetNoiseMakerCount()),
		Inventory + FVector2D(132, 35), Muted, 0.82f);
	if (Character->IsReloading())
	{
		UI.Bar(Inventory + FVector2D(0, -3), FVector2D(143, 3), Character->GetReloadProgress(), Amber);
	}
	if (Character->GetAmmoPickupFeedback() > 0.0f)
	{
		UI.Right(FString::Printf(TEXT("+%d к запасу"), Character->GetLastAmmoPickup()),
			Inventory + FVector2D(143, -20), AidColor, 0.9f, Bold);
	}
	if (Character->IsHealing())
	{
		const FVector2D At(Center.X - 67, Center.Y + 31);
		UI.Box(Backdrop, At, FVector2D(134, 33));
		UI.Center(TEXT("ЛЕЧЕНИЕ"), At + FVector2D(67, 11), AidColor, 0.85f, Bold);
		UI.Bar(At + FVector2D(11, 24), FVector2D(112, 3), Character->GetHealingProgress(), AidColor);
	}
}

void AStealthHUD::DrawTacticalMap(const AStealthGameMode& Mission, const AStealthCharacter& Character)
{
	const bool bUseFloorPlan = LaboratoryFloorPlan && GetWorld()->GetMapName().EndsWith(TEXT("ResearchFacility"));
	if (!MapBounds.bIsValid)
	{
		if (bUseFloorPlan)
		{
			MapBounds = FBox2D(FVector2D(-100, -100), FVector2D(6300, 3500));
		}
		else
		{
			for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
			{
				const UStaticMeshComponent* Mesh = It->GetStaticMeshComponent();
				if (!Mesh || !Mesh->IsQueryCollisionEnabled() || Mesh->GetCollisionResponseToChannel(ECC_Pawn) != ECR_Block
					|| Mesh->Bounds.BoxExtent.Z < 35.0)
				{
					continue;
				}
				const FBox Bounds = Mesh->Bounds.GetBox();
				const FBox2D Footprint(FVector2D(Bounds.Min), FVector2D(Bounds.Max));
				MapObstacles.Add(Footprint);
				MapBounds += Footprint;
			}
			if (MapBounds.bIsValid) { MapBounds = MapBounds.ExpandBy(250.0); }
		}
	}

	const FStealthCanvas UI(*this, *Canvas);
	const FVector2D At = UI.Size * 0.5 - FVector2D(383, 232);
	UI.Box(FLinearColor(0.01f, 0.02f, 0.03f, 0.76f), FVector2D::ZeroVector, UI.Size);
	UI.Box(Panel, At, FVector2D(766, 464));
	UI.Box(Mint, At, FVector2D(766, 3));
	UI.Text(TEXT("КАРТА ОБЪЕКТА"), At + FVector2D(24, 19), Ink, 1.42f, Bold);
	UI.Right(TEXT("[M] / View  Закрыть"), At + FVector2D(742, 26), Muted, 0.9f);

	if (!MapBounds.bIsValid || MapBounds.GetArea() <= 0.0)
	{
		UI.Center(TEXT("Схема объекта недоступна"), UI.Size * 0.5, Muted);
		return;
	}

	const FVector2D MapAt = At + FVector2D(24, 60);
	const FVector2D MapSize(513, 360);
	UI.Box(FLinearColor(0.027f, 0.045f, 0.051f), MapAt, MapSize);
	const FVector2D Extent = MapBounds.GetSize();
	const double Fit = FMath::Min(MapSize.X / Extent.X, MapSize.Y / Extent.Y);
	const FVector2D TopLeft = MapAt + (MapSize - Extent * Fit) * 0.5;
	const auto ProjectMap = [this, TopLeft, Fit](FVector2D Position)
	{
		return TopLeft + FVector2D(Position.X - MapBounds.Min.X, MapBounds.Max.Y - Position.Y) * Fit;
	};
	if (bUseFloorPlan)
	{
		DrawTextureSimple(LaboratoryFloorPlan, TopLeft.X * UI.Scale, TopLeft.Y * UI.Scale,
			Extent.X * Fit * UI.Scale / LaboratoryFloorPlan->GetSizeX(), false);
	}
	for (const FBox2D& Obstacle : MapObstacles)
	{
		const FVector2D Position = ProjectMap(FVector2D(Obstacle.Min.X, Obstacle.Max.Y));
		const FVector2D Size = Obstacle.GetSize() * Fit;
		UI.Box(FLinearColor(0.27f, 0.34f, 0.39f), Position, FVector2D(FMath::Max(1.0, Size.X), FMath::Max(1.0, Size.Y)));
	}

	const EStealthMissionStep MissionStep = Mission.GetMissionStep();
	const bool bCanExtract = Mission.CanExtract();
	const bool bPursued = Mission.GetMissionStage() == EStealthMissionStage::Evade;
	const FLinearColor ExitColor = bCanExtract ? (bPursued ? Amber : Mint) : Muted;
	const FLinearColor PlayerColor(0.48f, 0.81f, 1.0f);
	const FVector2D PlayerPin = ProjectMap(FVector2D(Character.GetActorLocation()));

	TOptional<FVector> Destination;
	const AStealthKeycard* Spare = nullptr;
	const AActor* GuardOrDrop = nullptr;
	for (TActorIterator<AStealthSupplyPickup> It(GetWorld()); It; ++It)
	{
		const FVector Position = It->GetActorLocation() +
			(It->ActorHasTag(TEXT("Mission.ShelfMedkit")) ? It->GetActorForwardVector() * 65.0 : FVector::ZeroVector);
		const FVector2D Pin = ProjectMap(FVector2D(Position));
		const bool bMedkit = It->GetKind() == EStealthSupplyKind::Medkit;
		UI.Box(Panel, Pin - FVector2D(8, 8), FVector2D(16, 16));
		DrawSupplyIcon(UI, Pin, bMedkit, bMedkit ? AidColor : Amber);
	}
	const auto MarkObjective = [&](const AActor& Target, const TCHAR* Label)
	{
		Destination = Target.GetActorLocation();
		const FVector2D Pin = ProjectMap(FVector2D(Destination.GetValue()));
		UI.Box(Panel, Pin - FVector2D(7, 7), FVector2D(14, 14));
		UI.Box(Amber, Pin - FVector2D(4, 4), FVector2D(8, 8));
		UI.Right(Label, Pin - FVector2D(11, 7), Amber, 0.86f);
	};
	switch (MissionStep)
	{
	case EStealthMissionStep::RetrieveData:
		for (TActorIterator<AStealthObjective> It(GetWorld()); It; ++It) { MarkObjective(**It, TEXT("Данные")); break; }
		break;
	case EStealthMissionStep::UploadData:
	case EStealthMissionStep::VerifyArchive:
		for (TActorIterator<AStealthOperationsTerminal> It(GetWorld()); It; ++It)
		{
			if (It->bVerifiesArchive == (MissionStep == EStealthMissionStep::VerifyArchive))
			{
				MarkObjective(**It, It->bVerifiesArchive ? TEXT("Сверка архива") : TEXT("Загрузка"));
				break;
			}
		}
		break;
	case EStealthMissionStep::RecoverKeycard:
		for (TActorIterator<AStealthKeycard> It(GetWorld()); It; ++It)
		{
			if (It->IsSpare()) { Spare = *It; }
			else { GuardOrDrop = *It; }
		}
		if (!GuardOrDrop)
		{
			for (TActorIterator<ASoundHearingNPC> It(GetWorld()); It; ++It)
			{
				if (It->bCarriesKeycard && !It->IsDead()) { GuardOrDrop = *It; break; }
			}
		}
		break;
	case EStealthMissionStep::Extract:
		break;
	}
	for (TActorIterator<AStealthExitZone> It(GetWorld()); It; ++It)
	{
		if (bCanExtract) { Destination = It->GetActorLocation(); }
		const FVector2D Pin = ProjectMap(FVector2D(It->GetActorLocation()));
		UI.Box(ExitColor, Pin - FVector2D(8, 8), FVector2D(16, 16));
		UI.Box(Panel, Pin - FVector2D(5, 5), FVector2D(10, 10));
	}

	const FVector2D Ruler = MapAt + FVector2D(MapSize.X - 15 - 2000 * Fit, MapSize.Y - 14);
	UI.Line(Ruler, Ruler + FVector2D(2000 * Fit, 0), Ink, 1.5f);
	UI.Center(TEXT("20 м"), Ruler + FVector2D(1000 * Fit, -9), Ink, 0.72f);

	const FVector2D Legend = At + FVector2D(555, 72);
	UI.Text(TEXT("ОБОЗНАЧЕНИЯ"), Legend, Muted, 0.82f);
	DrawSupplyIcon(UI, Legend + FVector2D(6, 36), true, AidColor);
	UI.Text(TEXT("Аптечка"), Legend + FVector2D(19, 29), Ink, 0.9f);
	DrawSupplyIcon(UI, Legend + FVector2D(6, 61), false, Amber);
	UI.Text(TEXT("Патроны"), Legend + FVector2D(19, 54), Ink, 0.9f);
	UI.Box(Amber, Legend + FVector2D(2, 82), FVector2D(8, 8));
	UI.Text(TEXT("Цель миссии"), Legend + FVector2D(19, 79), Ink, 0.9f);
	UI.Box(Track, Legend + FVector2D(0, 116), FVector2D(194, 1));
	UI.Text(TEXT("ТЕКУЩАЯ ЦЕЛЬ"), Legend + FVector2D(0, 135), Muted, 0.82f, Bold);
	const FString Active = Mission.GetObjectiveText();
	float Row = 159;
	for (const FString& Line : UI.Wrap(Active, 190, .94f))
	{
		UI.Text(Line, Legend + FVector2D(0, Row), Mint, .94f);
		Row += 18;
	}
	if (MissionStep == EStealthMissionStep::RecoverKeycard)
	{
		UI.Text(TEXT("ЛЮБОЙ ИЗ ВАРИАНТОВ"), Legend + FVector2D(0, Row + 6), Muted, .78f, Bold);
		Row += 34;
		const auto DrawOption = [&](const AActor* Target, const TCHAR* Letter, const TCHAR* Label)
		{
			if (!Target) { return; }
			const FVector Position = Target->GetActorLocation();
			FVector2D Pin = ProjectMap(FVector2D(Position));
			// Keep the player visible when standing beside a pickup.
			if (FMath::Abs(Pin.X - PlayerPin.X) < 16 && FMath::Abs(Pin.Y - PlayerPin.Y) < 16)
			{
				const FVector2D Anchor = Pin;
				Pin.Y += Pin.Y <= PlayerPin.Y ? -18 : 18;
				UI.Line(Anchor, Pin, Amber, 1.5f);
			}
			for (const FVector2D Center : {Pin, Legend + FVector2D(8, Row)})
			{
				UI.Box(Panel, Center - FVector2D(9, 9), FVector2D(18, 18));
				UI.Box(Amber, Center - FVector2D(8, 8), FVector2D(16, 16));
				UI.Center(Letter, Center, Panel, .84f, Bold);
			}
			UI.Text(Label, Legend + FVector2D(22, Row - 7), Ink, .85f);
			UI.Right(FString::Printf(TEXT("%d м"), FMath::RoundToInt(FVector::Dist2D(
				Character.GetActorLocation(), Position) / 100.0)), Legend + FVector2D(192, Row - 7), Muted, .85f);
			Row += 24;
		};
		DrawOption(Spare, TEXT("А"), TEXT("Запасной · Охрана 06"));
		DrawOption(GuardOrDrop, TEXT("Б"), Cast<AStealthKeycard>(GuardOrDrop)
			? TEXT("Пропуск на полу") : TEXT("Охранник архива"));
	}
	else if (Destination)
	{
		UI.Text(FString::Printf(TEXT("%d м по прямой"), FMath::RoundToInt(
			FVector::Dist2D(Character.GetActorLocation(), Destination.GetValue()) / 100.0)),
			Legend + FVector2D(0, Row + 4), Muted, 0.85f);
		Row += 24;
	}
	UI.Box(Panel, PlayerPin - FVector2D(6, 6), FVector2D(12, 12));
	UI.Box(PlayerColor, PlayerPin - FVector2D(3, 3), FVector2D(6, 6));
	const FVector2D ExitRow = Legend + FVector2D(0, Row + 17);
	UI.Box(ExitColor, ExitRow, FVector2D(12, 12));
	UI.Box(Panel, ExitRow + FVector2D(2, 2), FVector2D(8, 8));
	UI.Text(TEXT("Точка эвакуации"), ExitRow + FVector2D(19, -2), ExitColor, 0.9f);
	const TCHAR* ExitStatus = !bCanExtract ? TEXT("Откроется после выполнения задач")
		: bPursued ? TEXT("Оторвитесь от охраны") : TEXT("Доступна");
	const float StatusScale = FMath::Min(.82f, 183.0f / FMath::Max(1.0f, UI.Measure(ExitStatus, 1.0f).X));
	UI.Text(ExitStatus, ExitRow + FVector2D(0, 20), Muted, StatusScale);
	UI.Text(TEXT("Игра на паузе"), At + FVector2D(24, 432), Muted, 0.86f);
}

namespace
{
struct FVisualThreat
{
	FVector2D Direction;
	float Level;
	bool bConfirmed;
};

void DrawBearing(const FStealthCanvas& UI, const FVisualThreat& Threat, TConstArrayView<FBox2D> Markers)
{
	const FVector2D Axis = Threat.Direction;
	const FVector2D Side(-Axis.Y, Axis.X);
	const FVector2D Center = UI.Size * .5;
	const FLinearColor Color = Threat.bConfirmed ? Red : Amber;
	// Slide along the same bearing if a label occupies the usual position.
	FVector2D Base = Center + Axis * 80.;
	for (const double Radius : {80., 56., 104., 34.})
	{
		const FVector2D Candidate = Center + Axis * Radius;
		if (!Markers.ContainsByPredicate([&](const FBox2D& Rect) { return Rect.ExpandBy(18.).IsInside(Candidate); }))
		{
			Base = Candidate;
			break;
		}
	}
	const FVector2D Tip = Base + Axis * 8.;
	UI.Triangle(Tip + Axis * 2., Base - Side * 8., Base + Side * 8., Panel);
	UI.Triangle(Tip, Base - Side * 6., Base + Side * 6., Color);
	const FVector2D Band = Base - Axis * 4.;
	UI.Line(Band - Side * 14., Band + Side * 14., Panel, 5);
	const FVector2D Fill = Side * (3.f + 10.f * Threat.Level);
	UI.Line(Band - Fill, Band + Fill, Color, 2.5f);
}

void DrawStateIcon(const FStealthCanvas& UI, const FVector2D At, EStealthAIState State, bool bNoise)
{
	if (bNoise) { DrawWave(UI, At, Panel); }
	else if (State == EStealthAIState::Search)
	{
		const FVector2D Center = At - FVector2D(1.5, 1.5);
		for (int32 I = 0; I < 12; ++I)
		{
			UI.Line(Center + FVector2D(4, 0).GetRotated(I * 30.), Center + FVector2D(4, 0).GetRotated((I+1) * 30.), Panel, 1.7f);
		}
		UI.Line(Center + FVector2D(3,3), Center + FVector2D(7,7), Panel, 2);
	}
	else
	{
		UI.Center(State == EStealthAIState::Chase ? TEXT("!") : State == EStealthAIState::Suspicious ? TEXT("?") : TEXT(">"),
			At, Panel, .91f, Bold);
	}
}
}

void AStealthHUD::DrawGuardIndicators(const AStealthCharacter& Character, bool bPursued)
{
	const APlayerController* PC = GetOwningPlayerController();
	if (!PC) { return; }
	const FStealthCanvas UI(*this, *Canvas);
	FVector Eye;
	FRotator View;
	PC->GetPlayerViewPoint(Eye, View);
	const FVector Forward = View.Vector();
	const FVector Facing = FRotator(0, View.Yaw, 0).Vector();
	const FVector Right(-Facing.Y, Facing.X, 0);
	const bool bHiding = Character.IsHiding();
	const FBox2D Window = bHiding
		? FBox2D({UI.Size.X * .31, UI.Size.Y * .27}, {UI.Size.X * .69, UI.Size.Y * .73})
		: FBox2D({6, 105}, UI.Size - FVector2D(6, 64));
	TArray<FBox2D, TInlineAllocator<8>> Occupied;
	TArray<FVisualThreat, TInlineAllocator<8>> Threats;
	float Level = 0.f;
	bool bChasing = false;
	bool bConfirmed = false;
	for (TActorIterator<ASoundHearingNPC> It(GetWorld()); It; ++It)
	{
		const ASoundHearingNPC& Guard = **It;
		const auto* AI = Cast<AStealthAIController>(Guard.GetController());
		if (!AI || Guard.IsDead() || Guard.IsHidden() || !Guard.GetMesh()->IsVisible() || Guard.GetMesh()->bHiddenInGame) { continue; }
		const EStealthAIState State = AI->GetAIState();
		bChasing |= State == EStealthAIState::Chase;
		const float Detection = AI->GetDetectionLevel();
		Level = FMath::Max(Level, Detection);
		const bool bWatching = AI->IsPlayerVisible() && !Character.IsConcealed() && Detection > .015f;
		const FVector Offset = Guard.GetActorLocation() - Eye;
		const bool bCanMark = State != EStealthAIState::Patrol && Offset.Dot(Forward) > 0.
			&& Offset.SizeSquared() <= FMath::Square(2500.);
		if (!bCanMark && !bWatching) { continue; }

		// Observer sight and camera visibility are independent. Require a clear ray
		// to an actual body sample, never to the empty space above the head.
		FCollisionQueryParams Query(SCENE_QUERY_STAT(GuardHUD), true, &Character);
		Query.AddIgnoredActor(&Guard);
		const float HalfHeight = Guard.GetSimpleCollisionHalfHeight();
		bool bClear = false, bOnScreen = false;
		for (const float Fraction : {.74f, .32f, -.16f})
		{
			const FVector Sample = Guard.GetActorLocation() + FVector(0,0,HalfHeight * Fraction);
			bool bInView = false;
			if (bCanMark)
			{
				const FVector Pixel = Project(Sample, false);
				bInView = Window.IsInside(FVector2D(Pixel.X, Pixel.Y) / UI.Scale);
			}
			if (!bInView && (!bWatching || bClear)) { continue; }
			if (GetWorld()->LineTraceTestByChannel(Eye, Sample, ECC_Visibility, Query)) { continue; }
			bClear = true;
			if (bInView) { bOnScreen = true; break; }
		}

		if (bWatching && bClear && (!bHiding || bOnScreen))
		{
			const bool bChase = State == EStealthAIState::Chase;
			bConfirmed |= bChase;
			const FVector2D Direction(Offset.Dot(Right), -Offset.Dot(Facing));
			Threats.Add({Direction.GetSafeNormal(), Detection, bChase});
		}
		if (!bOnScreen) { continue; }

		const bool bNoise = AI->IsInvestigatingSound();
		const FLinearColor Color = State == EStealthAIState::Chase ? Red : State == EStealthAIState::Search
			? SearchOrange : State == EStealthAIState::Investigate ? NoiseBlue : Amber;
		const TCHAR* Label = State == EStealthAIState::Chase ? TEXT("ПОГОНЯ") : State == EStealthAIState::Search
			? TEXT("ПОИСК") : State == EStealthAIState::Suspicious ? TEXT("ПОДОЗРЕНИЕ") : bNoise ? TEXT("ШУМ") : TEXT("ПРОВЕРКА");
		const FVector Screen = Project(Guard.GetActorLocation() + FVector(0, 0, HalfHeight + 15), false);
		const FVector2D Anchor(Screen.X / UI.Scale, Screen.Y / UI.Scale);
		const FVector2D TextSize = UI.Measure(Label, .73f, Bold);
		// Keep the marker attached to its guard. Drop the caption when crowded.
		for (bool bCompact : {false, true})
		{
			// The central meter already names this observer's suspicion.
			if (!bCompact && bWatching && !bPursued && State == EStealthAIState::Suspicious) { continue; }
			const FVector2D Size(bCompact ? 22. : TextSize.X + 32., 20);
			const FVector2D At(FMath::Clamp(Anchor.X - Size.X * .5, Window.Min.X, Window.Max.X - Size.X),
				FMath::Max(Window.Min.Y, Anchor.Y - 24.));
			const FBox2D Bounds(At, At + Size);
			if (Bounds.Max.Y + 4 > Window.Max.Y || Occupied.ContainsByPredicate([&](const FBox2D& Other)
				{ return Other.Intersect(Bounds.ExpandBy(3.)); })) { continue; }
			Occupied.Add(Bounds);
			UI.Box(Panel, At, Size);
			UI.Box(Color, At + FVector2D(2,2), {18,16});
			DrawStateIcon(UI, At + FVector2D(11,10), State, bNoise);
			if (!bCompact) { UI.Text(Label, At + FVector2D(25, 10 - TextSize.Y * .5), Ink, .73f, Bold); }
			const FVector2D Pin = At + FVector2D(Size.X * .5, 20);
			UI.Triangle(Pin - FVector2D(4,0), Pin + FVector2D(4,0), Pin + FVector2D(0,4), Color);
#if WITH_DEV_AUTOMATION_TESTS
			DrawnGuardMarkers.Add(Bounds);
#endif
			break;
		}
	}

	// Strongest observer wins when bearings are nearly identical. Never keep
	// a direction after contact ends, even while the anonymous meter decays.
	Threats.Sort([](const FVisualThreat& A, const FVisualThreat& B)
	{
		return A.bConfirmed != B.bConfirmed ? A.bConfirmed : A.Level > B.Level;
	});
	TArray<FVector2D, TInlineAllocator<8>> Bearings;
	for (const auto& Threat : Threats)
	{
		if (Bearings.ContainsByPredicate([&](FVector2D D) { return (D | Threat.Direction) > .92; })) { continue; }
		Bearings.Add(Threat.Direction);
		DrawBearing(UI, Threat, Occupied);
#if WITH_DEV_AUTOMATION_TESTS
		DrawnThreatDirections.Add(Threat.Direction);
#endif
	}

	const double Now = GetWorld()->GetTimeSeconds();
	const float Delta = LastDetectionUpdate < 0. ? GetWorld()->GetDeltaSeconds() : float(Now - LastDetectionUpdate);
	LastDetectionUpdate = Now;
	const float Speed = Level > DisplayedDetection ? 18.f : 10.f;
	DisplayedDetection = FMath::Lerp(DisplayedDetection, Level, 1.f - FMath::Exp(-Speed * FMath::Max(0.f, Delta)));
	if (FMath::Abs(DisplayedDetection - Level) < .001f) { DisplayedDetection = Level; }
	if (DisplayedDetection < .015f && !bPursued) { return; }

	const bool bSearching = bPursued && !bChasing;
	const FLinearColor Color = bChasing ? Red : bSearching ? SearchOrange : Amber;
	const FVector2D Meter(UI.Size.X * .5 - 66., 52);
	const bool bShowBar = DisplayedDetection >= .015f;
	UI.Box(Backdrop, Meter, {132, bShowBar ? 28. : 20.});
	UI.Center(bConfirmed ? TEXT("ВАС ЗАМЕТИЛИ") : bChasing ? TEXT("ПОГОНЯ") : bSearching ? TEXT("ПОИСК") : TEXT("ПОДОЗРЕНИЕ"),
		Meter + FVector2D(66, 10), Color, .78f, Bold);
	if (bShowBar) { UI.Bar(Meter + FVector2D(10, 20), {112, 4}, DisplayedDetection, Color); }
}

void AStealthHUD::DrawMissionResult(const AStealthGameMode& Mission)
{
	const FStealthCanvas UI(*this, *Canvas);
	const FVector2D Center = UI.Size * 0.5;
	const FVector2D At = Center - FVector2D(220, 184);
	const bool bWon = Mission.GetMissionState() == EStealthMissionState::Won;
	const FLinearColor Accent = bWon ? Mint : Red;
	UI.Box(FLinearColor(0.01f, 0.02f, 0.03f, 0.82f), FVector2D::ZeroVector, UI.Size);
	UI.Box(Panel, At, FVector2D(440, 368));
	UI.Box(Accent, At, FVector2D(440, 3));

	UI.Center(bWon ? TEXT("МИССИЯ ВЫПОЛНЕНА") : TEXT("МИССИЯ ПРОВАЛЕНА"),
		At + FVector2D(220, 32), Accent, 1.22f, Bold);
	const TCHAR* Result = TEXT("Охрана вас нейтрализовала.");
	switch (Mission.GetMissionRating())
	{
	case EStealthRating::Ghost: Result = TEXT("Призрак"); break;
	case EStealthRating::QuietInfiltration: Result = TEXT("Тихое проникновение"); break;
	case EStealthRating::UnseenEscape: Result = TEXT("Незаметный побег"); break;
	case EStealthRating::Mixed: Result = TEXT("Смешанное прохождение"); break;
	case EStealthRating::Unrated: break;
	}
	UI.Center(Result, At + FVector2D(220, 65), Ink, bWon ? 1.68f : 1.2f, Bold);
	const FStealthMissionStats& Stats = Mission.GetMissionStats();
	const int32 Seconds = FMath::FloorToInt(Stats.ElapsedSeconds);
	UI.Center(FString::Printf(TEXT("ВРЕМЯ  %02d:%02d      ДАННЫЕ  %s"), Seconds / 60, Seconds % 60,
		Mission.HasObjective() ? TEXT("ПОЛУЧЕНЫ") : TEXT("НЕ ПОЛУЧЕНЫ")), At + FVector2D(220, 99), Muted, 0.88f);

	UI.Box(Track, At + FVector2D(30, 120), FVector2D(380, 1));
	auto Row = [&](int32 Index, const TCHAR* Label, const FString& Value)
	{
		const double Y = 134 + Index * 27;
		UI.Text(Label, At + FVector2D(32, Y), Muted);
		UI.Right(Value, At + FVector2D(408, Y), Ink, 1.f, Bold);
	};
	Row(0, TEXT("Обнаружения"), FString::FromInt(Stats.DetectionEpisodes));
	Row(1, TEXT("Подозрения"), FString::FromInt(Stats.VisualSuspicions));
	Row(2, TEXT("Охранников нейтрализовано"), FString::FromInt(Stats.GuardsNeutralized));
	Row(3, TEXT("Полученный урон"), FText::AsNumber(Stats.DamageTaken).ToString());
	Row(4, TEXT("Приманок использовано"), FString::FromInt(Stats.DecoysUsed));

	const FVector2D ButtonAt = At + FVector2D(30, 282);
	const FVector2D ButtonSize(380, 43);
	AddHitBox(ButtonAt * UI.Scale, ButtonSize * UI.Scale, RestartHitBox, true);
	float MouseX, MouseY;
	const APlayerController* PC = GetOwningPlayerController();
	const bool bHovered = PC && PC->GetMousePosition(MouseX, MouseY)
		&& GetHitBoxAtCoordinates(FVector2D(MouseX, MouseY), true) == GetHitBoxWithName(RestartHitBox);
	const FLinearColor ButtonColor = bHovered ? FMath::Lerp(Accent, FLinearColor::White, 0.25f) : Accent;
	UI.Box(ButtonColor, ButtonAt, ButtonSize);
	UI.Center(TEXT("Перезапустить миссию"), ButtonAt + ButtonSize * 0.5, Panel, 1.16f, Bold, false);
	UI.Center(TEXT("Enter / кнопка меню"), At + FVector2D(220, 345), Muted, 0.78f);
}

void AStealthHUD::NotifyHitBoxClick(FName BoxName)
{
	Super::NotifyHitBoxClick(BoxName);
	if (AStealthPlayerController* Controller = Cast<AStealthPlayerController>(GetOwningPlayerController());
		Controller && BoxName.ToString().StartsWith(TEXT("Menu")))
	{
		Controller->HandleMenuButton(BoxName);
		return;
	}
	if (BoxName == RestartHitBox)
	{
		if (AStealthPlayerController* PC = Cast<AStealthPlayerController>(GetOwningPlayerController()))
		{
			PC->RestartMission();
		}
	}
}
