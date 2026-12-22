// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/AesirCombatHUDWidget.h"
#include "UI/SAesirSkillGuide.h"
#include "Widgets/SOverlay.h"

#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AI/Boss/AesirBossActionComponent.h"
#include "AI/Companion/AesirCompanionCombatComponent.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Tags/AesirGameplayTags.h"
#include "Internationalization/TextKey.h"
#include "Blueprint/WidgetTree.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/ProgressBar.h"
#include "Components/SafeZone.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/Font.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Framework/Flow/AesirLevelFlowDirector.h"
#include "Framework/Flow/AesirBossEntrance.h"
#include "Framework/Flow/AesirCampfireStart.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "AesirWarden.h"
#include "GameFramework/Pawn.h"
#include "GameplayEffect.h"
#include "Services/Companion/CompanionCombatSubsystem.h"

#define LOCTEXT_NAMESPACE "AesirCombatHUD"

namespace AesirHUD
{
	const FLinearColor Ivory(0.96f, 0.91f, 0.79f);
	const FLinearColor Steel(0.72f, 0.90f, 1.0f);
	const FLinearColor Frost(0.39f, 0.91f, 0.97f);
	const FLinearColor Brass(0.76f, 0.52f, 0.21f);
	const FLinearColor Night(0.008f, 0.019f, 0.031f, 0.87f);
	const FLinearColor Amber(1.0f, 0.72f, 0.22f);
	const FLinearColor Danger(1.0f, 0.39f, 0.31f);

	TArray<FGameplayAttribute> PlayerAttributes()
	{
		return {UAesirAttributeSet::GetHealthAttribute(), UAesirAttributeSet::GetMaxHealthAttribute(),
			UAesirPlayerAttributeSet::GetGuardPressureAttribute(), UAesirPlayerAttributeSet::GetMaxGuardPressureAttribute()};
	}

	TArray<FGameplayAttribute> BossAttributes()
	{
		return {UAesirAttributeSet::GetHealthAttribute(), UAesirAttributeSet::GetMaxHealthAttribute()};
	}

	bool HasHealth(UAbilitySystemComponent* ASC)
	{
		return IsValid(ASC) && ASC->HasAttributeSetForAttribute(UAesirAttributeSet::GetHealthAttribute());
	}

	bool IsLiveBoss(AActor* Actor, const UWorld* World)
	{
		if (!IsValid(Actor) || Actor->IsActorBeingDestroyed() || Actor->GetWorld() != World)
		{
			return false;
		}
		UAbilitySystemComponent* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Actor);
		return HasHealth(ASC) && ASC->GetNumericAttribute(UAesirAttributeSet::GetHealthAttribute()) > 0.0f &&
			ASC->GetNumericAttribute(UAesirAttributeSet::GetMaxHealthAttribute()) > 0.0f;
	}

	FText VitalsText(float Value, float Maximum)
	{
		if (!FMath::IsFinite(Value) || !FMath::IsFinite(Maximum) || Maximum <= 0.0f)
		{
			return LOCTEXT("NoHealth", "— / —");
		}
		FNumberFormattingOptions Format;
		Format.SetMaximumFractionalDigits(0);
		return FText::Format(LOCTEXT("HealthValue", "{0} / {1}"),
			FText::AsNumber(FMath::Clamp(Value, 0.0f, Maximum), &Format), FText::AsNumber(Maximum, &Format));
	}
}

float UAesirCombatHUDWidget::SafeRatio(float Value, float Maximum)
{
	return FMath::IsFinite(Value) && FMath::IsFinite(Maximum) && Maximum > 0.0f
		? FMath::Clamp(Value / Maximum, 0.0f, 1.0f) : 0.0f;
}

TSharedRef<SWidget> UAesirCombatHUDWidget::RebuildWidget()
{
	BuildDefaultHUDTree(WidgetTree);
	TSharedRef<SWidget> Content = Super::RebuildWidget();
	SkillGuide.Reset();
	if (IsDesignTime()) return Content;
	TSharedRef<SAesirSkillGuide> Guide = SNew(SAesirSkillGuide);
	SkillGuide = Guide;
	return SNew(SOverlay)
		+ SOverlay::Slot()[Content]
		+ SOverlay::Slot()[Guide];
}

void UAesirCombatHUDWidget::ResolveWidgets()
{
	PlayerHealthBar = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_PlayerHealth")));
	PlayerHealthTrail = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_PlayerHealthTrail")));
	GuardPressureBar = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_GuardPressure")));
	HealthValueText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_PlayerHealth")));
	GuardStateText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_GuardState")));
	CachedBossPanel = GetWidgetFromName(TEXT("BossPanel"));
	BossHealthBar = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_BossHealth")));
	BossNameText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_BossName")));
	BossDivider = GetWidgetFromName(TEXT("Img_BossDivider"));
	BossPoiseBar = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_BossPoise")));
	BossPoiseText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_BossPoiseState")));
	AbilityPanel = Cast<UHorizontalBox>(GetWidgetFromName(TEXT("HB_Abilities")));
	BossTelegraphPanel = Cast<UBorder>(GetWidgetFromName(TEXT("BossTelegraphPanel")));
	BossTelegraphText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_BossTelegraph")));
	MessageStrip = Cast<UBorder>(GetWidgetFromName(TEXT("HUDMessageStrip")));
	DiscoveryText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_AliceDiscovery")));
	RoutePanel = GetWidgetFromName(TEXT("RouteHintPanel"));
	RouteText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_RouteHint")));
	CombatCalloutText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_CombatCallout")));
	AlicePanel = Cast<UBorder>(GetWidgetFromName(TEXT("AliceCombatPanel")));
	AliceBurstText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_AliceBurstState")));
	AlicePoiseBurstText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_AlicePoiseBurst")));
	AliceResourceBar = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_AliceResource")));
	AliceResourceText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_AliceResource")));
}

void UAesirCombatHUDWidget::EnsureCombatReadouts()
{
	if (!WidgetTree)
	{
		return;
	}

	UCanvasPanel* RootCanvas = Cast<UCanvasPanel>(GetWidgetFromName(TEXT("HUDCanvas")));
	if (!RootCanvas)
	{
		if (USafeZone* SafeZone = Cast<USafeZone>(WidgetTree->RootWidget))
		{
			RootCanvas = Cast<UCanvasPanel>(SafeZone->GetContent());
		}
		else
		{
			RootCanvas = Cast<UCanvasPanel>(WidgetTree->RootWidget);
		}
	}
	if (!RootCanvas)
	{
		return;
	}

	UFont* Font = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
	if (!Font)
	{
		Font = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto"));
	}

	auto CreateLabel = [this, Font](FName Name, int32 FontSize, ETextJustify::Type Alignment)
	{
		UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
		Label->bIsVariable = false;
		FSlateFontInfo FontInfo(Font, FontSize, TEXT("Regular"));
		FontInfo.OutlineSettings.OutlineSize = 1;
		FontInfo.OutlineSettings.OutlineColor = FLinearColor(0.01f, 0.01f, 0.015f, 0.95f);
		Label->SetFont(FontInfo);
		Label->SetJustification(Alignment);
		Label->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
		Label->SetShadowOffset(FVector2D(0.0f, 1.5f));
		Label->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.75f));
		return Label;
	};

	auto Place = [RootCanvas](UWidget* Widget, FVector2D Anchor, FVector2D Alignment, FVector2D Position)
	{
		UCanvasPanelSlot* Slot = RootCanvas->AddChildToCanvas(Widget);
		Slot->SetAnchors(FAnchors(Anchor.X, Anchor.Y));
		Slot->SetAlignment(Alignment);
		Slot->SetPosition(Position);
		Slot->SetAutoSize(true);
	};

	auto CreatePanel = [this](FName Name, FMargin PanelPadding)
	{
		UBorder* Panel = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), Name);
		FSlateBrush Brush;
		Brush.DrawAs = ESlateBrushDrawType::RoundedBox;
		Brush.OutlineSettings = FSlateBrushOutlineSettings(
			FVector4(2.0f), FSlateColor(FLinearColor(0.50f, 0.34f, 0.15f, 0.78f)), 1.0f);
		Brush.TintColor = FSlateColor(AesirHUD::Night);
		Panel->SetBrush(Brush);
		Panel->SetPadding(PanelPadding);
		Panel->SetVisibility(ESlateVisibility::Collapsed);
		return Panel;
	};

	// A pair of small metal studs echo the end caps of the authored health bars.
	auto FrameMessage = [this](UBorder* Panel, UWidget* Content)
	{
		auto* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
		Panel->SetContent(Row);
		auto AddStud = [this, Row]()
		{
			auto* Stud = WidgetTree->ConstructWidget<UImage>();
			Stud->SetDesiredSizeOverride(FVector2D(7.0, 7.0));
			Stud->SetColorAndOpacity(AesirHUD::Brass);
			Stud->SetRenderTransformAngle(45.f);
			Row->AddChildToHorizontalBox(Stud)->SetVerticalAlignment(VAlign_Center);
		};
		AddStud();
		Row->AddChildToHorizontalBox(Content)->SetPadding(FMargin(15.f, 0.f));
		AddStud();
	};

	// Older cooked HUDs have a decorative divider immediately below the health frame.
	// Use that space for live poise and keep the attack warning below both rows.
	double TelegraphTop = 150.0;
	auto* BossCanvas = Cast<UCanvasPanel>(CachedBossPanel.Get());
	UWidget* HealthFrame = GetWidgetFromName(TEXT("BossHealthFrame"));
	auto* HealthSlot = HealthFrame ? Cast<UCanvasPanelSlot>(HealthFrame->Slot) : nullptr;
	auto* BossSlot = BossCanvas ? Cast<UCanvasPanelSlot>(BossCanvas->Slot) : nullptr;
	if (BossSlot && HealthSlot && HealthFrame->GetParent() == BossCanvas && HealthSlot->GetSize().X > 80.0)
	{
		const FVector2D Row = HealthSlot->GetPosition() + FVector2D(0.0, HealthSlot->GetSize().Y + 1.0);
		constexpr double LabelWidth = 72.0;
		constexpr double RowHeight = 26.0;
		if (!BossPoiseText.IsValid())
		{
			UTextBlock* Label = CreateLabel(TEXT("Txt_BossPoiseState"), 15, ETextJustify::Center);
			Label->SetVisibility(ESlateVisibility::Collapsed);
			UCanvasPanelSlot* LabelSlot = BossCanvas->AddChildToCanvas(Label);
			LabelSlot->SetPosition(Row);
			LabelSlot->SetSize(FVector2D(LabelWidth, RowHeight));
			BossPoiseText = Label;
		}
		if (!BossPoiseBar.IsValid())
		{
			UProgressBar* Bar = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass(), TEXT("PB_BossPoise"));
			Bar->bIsVariable = false;
			Bar->SetBarFillStyle(EProgressBarFillStyle::Scale);
			Bar->SetBorderPadding(FVector2D(1.0, 1.0));
			Bar->SetFillColorAndOpacity(AesirHUD::Amber);
			Bar->SetVisibility(ESlateVisibility::Collapsed);
			UCanvasPanelSlot* BarSlot = BossCanvas->AddChildToCanvas(Bar);
			BarSlot->SetPosition(Row + FVector2D(LabelWidth + 4.0, 9.0));
			BarSlot->SetSize(FVector2D(HealthSlot->GetSize().X - LabelWidth - 7.0, 8.0));
			BossPoiseBar = Bar;
		}
		FVector2D PanelSize = BossSlot->GetSize();
		PanelSize.Y = FMath::Max(PanelSize.Y, Row.Y + RowHeight);
		BossSlot->SetSize(PanelSize);
		TelegraphTop = FMath::Max(TelegraphTop, BossSlot->GetPosition().Y + PanelSize.Y + 8.0);
	}
	if (!BossTelegraphText.IsValid())
	{
		UBorder* Panel = CreatePanel(TEXT("BossTelegraphPanel"), FMargin(15.0f, 7.0f));
		UTextBlock* Label = CreateLabel(TEXT("Txt_BossTelegraph"), 24, ETextJustify::Center);
		Label->SetVisibility(ESlateVisibility::Collapsed);
		Label->SetWrapTextAt(680.f);
		FrameMessage(Panel, Label);
		Place(Panel, FVector2D(0.5f, 0.0f), FVector2D(0.5f, 0.0f), FVector2D(0.0, TelegraphTop));
		BossTelegraphPanel = Panel;
		BossTelegraphText = Label;
	}
	if (!DiscoveryText.IsValid())
	{
		auto* Label = CreateLabel(TEXT("Txt_AliceDiscovery"), 23, ETextJustify::Center);
		Label->SetColorAndOpacity(FSlateColor(AesirHUD::Ivory));
		Label->SetVisibility(ESlateVisibility::Collapsed);
		Label->SetWrapTextAt(820.f);
		DiscoveryText = Label;
		// In Main the two runtime messages occupy a single lane. Leave a custom
		// Blueprint callout in its authored slot if the designer already supplied one.
		if (CombatCalloutText.IsValid())
		{
			Place(Label, FVector2D(0.5, 0.74), FVector2D(0.5, 0.5), FVector2D::ZeroVector);
		}
		else
		{
			UBorder* Strip = CreatePanel(TEXT("HUDMessageStrip"), FMargin(16.f, 10.f));
			auto* Messages = WidgetTree->ConstructWidget<UOverlay>();
			Messages->AddChildToOverlay(Label)->SetHorizontalAlignment(HAlign_Center);
			UTextBlock* Callout = CreateLabel(TEXT("Txt_CombatCallout"), 24, ETextJustify::Center);
			Callout->SetWrapTextAt(820.f);
			Callout->SetVisibility(ESlateVisibility::Collapsed);
			Messages->AddChildToOverlay(Callout)->SetHorizontalAlignment(HAlign_Center);
			CombatCalloutText = Callout;
			MessageStrip = Strip;
			FrameMessage(Strip, Messages);
			Place(Strip, FVector2D(0.5, 0.74), FVector2D(0.5, 0.5), FVector2D::ZeroVector);
		}
	}
	if (!RoutePanel.IsValid())
	{
		auto* Panel = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("RouteHintPanel"));
		auto AddOrnament = [this, Panel](bool bMirror)
		{
			const auto* Ornament = Cast<UImage>(BossDivider.Get());
			if (!Ornament) return;
			auto* Rule = WidgetTree->ConstructWidget<UImage>();
			FSlateBrush Brush = Ornament->GetBrush();
			Brush.ImageSize = FVector2D(100.0, 18.0);
			Brush.Mirroring = bMirror ? ESlateBrushMirrorType::Horizontal : ESlateBrushMirrorType::NoMirror;
			Rule->SetBrush(Brush);
			Rule->SetColorAndOpacity(FLinearColor(0.91f, 0.65f, 0.31f, 0.95f));
			Panel->AddChildToHorizontalBox(Rule)->SetVerticalAlignment(VAlign_Center);
		};
		AddOrnament(false);
		auto* Label = CreateLabel(TEXT("Txt_RouteHint"), 21, ETextJustify::Center);
		Label->SetColorAndOpacity(FSlateColor(AesirHUD::Ivory));
		Panel->AddChildToHorizontalBox(Label)->SetPadding(FMargin(14.0f, 0.0f));
		AddOrnament(true);
		Panel->SetVisibility(ESlateVisibility::Collapsed);
		Place(Panel, FVector2D(0.5, 0.10), FVector2D(0.5, 0.5), FVector2D::ZeroVector);
		RoutePanel = Panel;
		RouteText = Label;
	}
	if (!CombatCalloutText.IsValid())
	{
		UTextBlock* Label = CreateLabel(TEXT("Txt_CombatCallout"), 26, ETextJustify::Center);
		Label->SetVisibility(ESlateVisibility::Collapsed);
		Place(Label, FVector2D(0.5f, 0.72f), FVector2D(0.5f, 0.5f), FVector2D::ZeroVector);
		CombatCalloutText = Label;
	}
	if (!AlicePanel.IsValid())
	{
		UBorder* Panel = CreatePanel(TEXT("AliceCombatPanel"), FMargin(14.0f, 8.0f));
		USizeBox* Size = WidgetTree->ConstructWidget<USizeBox>();
		Size->SetWidthOverride(352.0f);
		Size->SetContent(Panel);
		const float BottomOffset = AbilityPanel && !AbilityEntries.IsEmpty() ? -180.0f : -64.0f;
		Place(Size, FVector2D(1.0f, 1.0f), FVector2D(1.0f, 1.0f), FVector2D(-72.0f, BottomOffset));
		UVerticalBox* Readouts = WidgetTree->ConstructWidget<UVerticalBox>();
		Panel->SetContent(Readouts);
		UTextBlock* Burst = CreateLabel(TEXT("Txt_AliceBurstState"), 21, ETextJustify::Left);
		Burst->SetAutoWrapText(true);
		Readouts->AddChildToVerticalBox(Burst);
		UTextBlock* PoiseBurst = CreateLabel(TEXT("Txt_AlicePoiseBurst"), 17, ETextJustify::Left);
		PoiseBurst->SetAutoWrapText(true);
		PoiseBurst->SetVisibility(ESlateVisibility::Collapsed);
		Readouts->AddChildToVerticalBox(PoiseBurst)->SetPadding(FMargin(0.0f, 4.0f, 0.0f, 0.0f));
		UTextBlock* Resource = CreateLabel(TEXT("Txt_AliceResource"), 17, ETextJustify::Left);
		Resource->SetColorAndOpacity(FSlateColor(AesirHUD::Ivory));
		Readouts->AddChildToVerticalBox(Resource)->SetPadding(FMargin(0.0f, 4.0f, 0.0f, 5.0f));
		UProgressBar* Bar = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass(), TEXT("PB_AliceResource"));
		FProgressBarStyle BarStyle;
		BarStyle.BackgroundImage.DrawAs = ESlateBrushDrawType::Image;
		BarStyle.BackgroundImage.TintColor = FSlateColor(FLinearColor(0.06f, 0.11f, 0.16f));
		BarStyle.FillImage.DrawAs = ESlateBrushDrawType::Image;
		BarStyle.FillImage.TintColor = FSlateColor(FLinearColor::White);
		Bar->SetWidgetStyle(BarStyle);
		Bar->SetBorderPadding(FVector2D::ZeroVector);
		Bar->SetFillColorAndOpacity(AesirHUD::Frost);
		USizeBox* Track = WidgetTree->ConstructWidget<USizeBox>();
		Track->SetHeightOverride(5.0f);
		Track->SetContent(Bar);
		Readouts->AddChildToVerticalBox(Track);
		AlicePanel = Panel;
		AliceBurstText = Burst;
		AlicePoiseBurstText = PoiseBurst;
		AliceResourceBar = Bar;
		AliceResourceText = Resource;
	}
}

void UAesirCombatHUDWidget::NativePreConstruct()
{
	Super::NativePreConstruct();
	ResolveWidgets();
	if (PlayerHealthBar) PlayerHealthBar->SetFillColorAndOpacity(HealthColor);
	if (GuardPressureBar) GuardPressureBar->SetFillColorAndOpacity(GuardColor);
	if (BossHealthBar) BossHealthBar->SetFillColorAndOpacity(HealthColor);
	if (IsDesignTime())
	{
		if (PlayerHealthBar) PlayerHealthBar->SetPercent(PreviewHealthRatio);
		if (PlayerHealthTrail) PlayerHealthTrail->SetPercent(PreviewHealthRatio);
		if (GuardPressureBar) GuardPressureBar->SetPercent(PreviewGuardRatio);
		if (HealthValueText) HealthValueText->SetText(AesirHUD::VitalsText(PreviewHealthRatio * 100.0f, 100.0f));
		if (CachedBossPanel) CachedBossPanel->SetVisibility(bPreviewBoss ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
		if (BossHealthBar) BossHealthBar->SetPercent(PreviewHealthRatio);
	}
}

void UAesirCombatHUDWidget::NativeConstruct()
{
	Super::NativeConstruct();
	ResolveWidgets();
	EnsureCombatReadouts();
	DisplayedAliceState.Reset();
	DisplayedAliceResource = INDEX_NONE;
	DisplayedAliceMaxResource = INDEX_NONE;
	if (UWorld* World = GetWorld())
	{
		RouteMarkers.Reset();
		CurrentMarker.Reset();
		AnnouncedMarkers.Reset();
		RouteCompanion.Reset();
		for (TActorIterator<AAesirCompanionCharacter> It(World); It; ++It)
			if (It->GetCompanionId() == TEXT("companion.alice")) { RouteCompanion = *It; break; }
		for (TActorIterator<AAesirBossEntrance> It(World); It; ++It)
		{
			if (It->IsRouteMarkerOnly()) RouteMarkers.Add(*It);
		}
		for (TActorIterator<AAesirCombatTutorial> It(World); It; ++It)
		{
			RouteLesson = *It;
			break;
		}
		for (TActorIterator<AAesirLevelFlowDirector> It(World); It; ++It)
		{
			FlowDirector = *It;
			break;
		}
	}
	RebuildAbilitySlots();
	RefreshHUDSources();
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimer(RefreshTimer, this, &UAesirCombatHUDWidget::RefreshHUDSources, 0.1f, true);
		if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			CombatCalloutHandle = Feedback->OnCombatCallout.AddUObject(
				this, &UAesirCombatHUDWidget::HandleCombatCallout);
		}
	}
}

void UAesirCombatHUDWidget::NativeDestruct()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RefreshTimer);
		if (CombatCalloutHandle.IsValid())
		{
			if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
			{
				Feedback->OnCombatCallout.Remove(CombatCalloutHandle);
			}
			CombatCalloutHandle.Reset();
		}
	}
	CombatCalloutTimeRemaining = 0.f;
	if (CombatCalloutText.IsValid()) CombatCalloutText->SetVisibility(ESlateVisibility::Collapsed);
	if (DiscoveryText.IsValid()) DiscoveryText->SetVisibility(ESlateVisibility::Collapsed);
	if (MessageStrip.IsValid()) MessageStrip->SetVisibility(ESlateVisibility::Collapsed);
	UnbindPlayer();
	UnbindBoss();
	Super::NativeDestruct();
}

void UAesirCombatHUDWidget::BindPlayer(APawn* Pawn)
{
	UAbilitySystemComponent* ASC = IsValid(Pawn) ? UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Pawn) : nullptr;
	if (BoundPlayer.Get() == Pawn && PlayerASC.Get() == ASC) return;
	UnbindPlayer();
	BoundPlayer = Pawn;
	PlayerASC = ASC;
	bHealthInitialized = false;
	if (ASC)
	{
		for (const FGameplayAttribute& Attribute : AesirHUD::PlayerAttributes())
		{
			PlayerAttributeHandles.Add(ASC->GetGameplayAttributeValueChangeDelegate(Attribute).AddUObject(
				this, &UAesirCombatHUDWidget::HandlePlayerAttributeChanged));
		}
	}
}

void UAesirCombatHUDWidget::UnbindPlayer()
{
	// The migrated Blueprint's original Construct graph also observes its first
	// pawn's HealthComponent. Release that legacy callback before switching pawns
	// or removing the HUD so it cannot write an obsolete health percentage.
	if (APawn* Pawn = BoundPlayer.Get())
	{
		if (UAesirHealthComponent* Health = Pawn->FindComponentByClass<UAesirHealthComponent>())
		{
			Health->OnHealthChanged.RemoveAll(this);
		}
	}
	if (UAbilitySystemComponent* ASC = PlayerASC.Get())
	{
		const TArray<FGameplayAttribute> Attributes = AesirHUD::PlayerAttributes();
		for (int32 Index = 0; Index < PlayerAttributeHandles.Num(); ++Index)
		{
			ASC->GetGameplayAttributeValueChangeDelegate(Attributes[Index]).Remove(PlayerAttributeHandles[Index]);
		}
	}
	PlayerAttributeHandles.Reset();
	PlayerASC.Reset();
	BoundPlayer.Reset();
}

void UAesirCombatHUDWidget::BindBoss(AActor* Boss)
{
	UAbilitySystemComponent* ASC = IsValid(Boss) ? UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Boss) : nullptr;
	UAesirCombatComponent* Combat = IsValid(Boss) ? Boss->FindComponentByClass<UAesirCombatComponent>() : nullptr;
	if (DisplayedBoss.Get() == Boss && BossASC.Get() == ASC && BossCombat.Get() == Combat) return;
	UnbindBoss();
	DisplayedBoss = Boss;
	BossASC = ASC;
	BossCombat = Combat;
	if (ASC)
	{
		for (const FGameplayAttribute& Attribute : AesirHUD::BossAttributes())
		{
			BossAttributeHandles.Add(ASC->GetGameplayAttributeValueChangeDelegate(Attribute).AddUObject(
				this, &UAesirCombatHUDWidget::HandleBossAttributeChanged));
		}
	}
	if (Combat)
	{
		BossTelegraphStartedHandle = Combat->OnAttackTelegraphStarted.AddUObject(
			this, &UAesirCombatHUDWidget::HandleBossTelegraphStarted);
		BossTelegraphEndedHandle = Combat->OnAttackTelegraphEnded.AddUObject(
			this, &UAesirCombatHUDWidget::HandleBossTelegraphEnded);
		EAesirAttackType AttackType;
		EAesirGuardInteraction GuardInteraction;
		if (Combat->GetActiveTelegraph(AttackType, GuardInteraction))
		{
			HandleBossTelegraphStarted(AttackType, GuardInteraction);
		}
	}
}

void UAesirCombatHUDWidget::UnbindBoss()
{
	if (UAesirCombatComponent* Combat = BossCombat.Get())
	{
		if (BossTelegraphStartedHandle.IsValid())
		{
			Combat->OnAttackTelegraphStarted.Remove(BossTelegraphStartedHandle);
		}
		if (BossTelegraphEndedHandle.IsValid())
		{
			Combat->OnAttackTelegraphEnded.Remove(BossTelegraphEndedHandle);
		}
	}
	BossTelegraphStartedHandle.Reset();
	BossTelegraphEndedHandle.Reset();
	if (UAbilitySystemComponent* ASC = BossASC.Get())
	{
		const TArray<FGameplayAttribute> Attributes = AesirHUD::BossAttributes();
		for (int32 Index = 0; Index < BossAttributeHandles.Num(); ++Index)
		{
			ASC->GetGameplayAttributeValueChangeDelegate(Attributes[Index]).Remove(BossAttributeHandles[Index]);
		}
	}
	BossAttributeHandles.Reset();
	BossCombat.Reset();
	BossASC.Reset();
	DisplayedBoss.Reset();
	RefreshBossPoise();
	HandleBossTelegraphEnded();
}

void UAesirCombatHUDWidget::SetBossTarget(AActor* Target, FText DisplayName)
{
	bBossPinned = IsValid(Target) && Target->GetWorld() == GetWorld();
	PinnedBoss = bBossPinned ? Target : nullptr;
	PinnedBossName = MoveTemp(DisplayName);
	RefreshHUDSources();
}

void UAesirCombatHUDWidget::ClearBossTarget()
{
	bBossPinned = false;
	PinnedBoss.Reset();
	PinnedBossName = FText::GetEmpty();
	RefreshHUDSources();
}

void UAesirCombatHUDWidget::RefreshHUDSources()
{
	BindPlayer(GetOwningPlayerPawn());
	RefreshPlayerVitals();
	AActor* Candidate = bBossPinned ? PinnedBoss.Get() : nullptr;
	if (!bBossPinned)
	{
		if (const AAesirLevelFlowDirector* Director = FlowDirector.Get())
		{
			Candidate = Director->GetActiveEncounterBoss();
		}
	}
	if (!bBossPinned && !Candidate && bFollowLockedBoss && BoundPlayer.IsValid())
	{
		const UAesirTargetingComponent* Targeting = BoundPlayer->FindComponentByClass<UAesirTargetingComponent>();
		APawn* TargetPawn = Targeting ? Cast<APawn>(Targeting->GetCurrentTarget()) : nullptr;
		if (TargetPawn && Cast<AAesirBossAIController>(TargetPawn->GetController())) Candidate = TargetPawn;
	}
	BindBoss(AesirHUD::IsLiveBoss(Candidate, GetWorld()) ? Candidate : nullptr);
	RefreshBossVitals();
	RefreshRouteHint();
	RefreshAbilitySlots();
	RefreshAliceStatus();
}

void UAesirCombatHUDWidget::RefreshRouteHint()
{
	UWidget* Panel = RoutePanel.Get();
	if (!Panel || !RouteText.IsValid()) return;
	AActor* Nearby = nullptr;
	FText Hint;
	if (BoundPlayer.IsValid() && FlowDirector.IsValid() &&
		FlowDirector->GetFlowState() == EAesirLevelFlowState::Exploration &&
		!DisplayedBoss.IsValid() && (!RouteLesson.IsValid() || !RouteLesson->IsActive()))
	{
		for (const auto& Marker : RouteMarkers)
		{
			if (Marker.IsValid() && Marker->IsOnApproach(BoundPlayer->GetActorLocation()))
			{
				Nearby = Marker.Get();
				Hint = Marker->GetRouteHint();
				break;
			}
		}
		// The first route sign only comes into range near the foot of the stairs.
		AAesirCampfireStart* Camp = Cast<AAesirCampfireStart>(FlowDirector.Get());
		if (!Nearby && Camp && IsValid(Camp->GetExitLandmark()) &&
			FVector::DistSquared(BoundPlayer->GetActorLocation(), Camp->GetActorLocation()) < FMath::Square(750.0))
		{
			Nearby = Camp;
			const FVector Exit = Camp->GetExitLandmark()->GetActorLocation() - BoundPlayer->GetActorLocation();
			const double Turn = FMath::FindDeltaAngleDegrees(BoundPlayer->GetControlRotation().Yaw, Exit.Rotation().Yaw);
			if (FMath::Abs(Turn) > 130.0) Hint = LOCTEXT("CampBehind", "转身离开营火，前往石阶");
			else if (Turn > 35.0) Hint = LOCTEXT("CampRight", "向右转，前往石阶");
			else if (Turn < -35.0) Hint = LOCTEXT("CampLeft", "向左转，前往石阶");
			else Hint = LOCTEXT("CampAhead", "沿前路走向石阶");
		}
	}

	if (UTextBlock* Label = DiscoveryText.Get())
	{
		const auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
		const auto* AI = RouteCompanion.IsValid() ? Cast<AAesirCompanionAIController>(RouteCompanion->GetController()) : nullptr;
		const bool bShowDiscovery = AI && PC && !PC->IsCompanionChatOpen() &&
			!DisplayedBoss.IsValid() && (!RouteLesson.IsValid() || !RouteLesson->IsActive()) &&
			CombatCalloutTimeRemaining <= 0.f && FlowDirector.IsValid() &&
			FlowDirector->GetFlowState() == EAesirLevelFlowState::Exploration;
		FText InteractionHint = bShowDiscovery ? AI->GetDiscoveryHint() : FText::GetEmpty();
		if (bShowDiscovery && InteractionHint.IsEmpty() && AI->CanGreetAlice())
			InteractionHint = LOCTEXT("AliceGreet", "H    和艾莉打招呼");
		if (!InteractionHint.IsEmpty() && !Label->GetText().EqualTo(InteractionHint)) Label->SetText(InteractionHint);
		const ESlateVisibility MessageVisibility = !InteractionHint.IsEmpty() ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
		Label->SetVisibility(MessageVisibility);
		if (MessageStrip.IsValid() && CombatCalloutTimeRemaining <= 0.f)
		{
			MessageStrip->SetRenderOpacity(1.f);
			MessageStrip->SetVisibility(MessageVisibility);
		}
	}
	const double Now = GetWorld()->GetTimeSeconds();
	// A tutorial callout can outlast the walk to the next sign. Defer the
	// entry decision until there is room for the hint and it is still relevant.
	if (Nearby != CurrentMarker.Get() && (!Nearby || CombatCalloutTimeRemaining <= 0.0f))
	{
		CurrentMarker = Nearby;
		MarkerEnteredAt = Now;
		if (auto* Marker = Cast<AAesirBossEntrance>(Nearby); Marker && !AnnouncedMarkers.Contains(Marker))
		{
			if (!RouteCompanion.IsValid())
			{
				for (TActorIterator<AAesirCompanionCharacter> It(GetWorld()); It; ++It)
					if (It->GetCompanionId() == TEXT("companion.alice")) { RouteCompanion = *It; break; }
			}
			const auto* Alice = RouteCompanion.Get();
			const auto* AI = Alice ? Cast<AAesirCompanionAIController>(Alice->GetController()) : nullptr;
			const auto* Health = Alice ? Alice->FindComponentByClass<UAesirHealthComponent>() : nullptr;
			const auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
			if (AI && !AI->IsWaitingForPlayerCommand() && Health && !Health->IsDead() &&
				PC && !PC->IsCompanionChatOpen() &&
				FVector::DistSquared(Alice->GetActorLocation(), BoundPlayer->GetActorLocation()) < FMath::Square(850.0))
			{
				const FText& CompanionHint = Marker->GetAliceRouteHint();
				if (!CompanionHint.IsEmpty())
				{
					AnnouncedMarkers.Add(Marker);
					Hint = CompanionHint;
					UE_LOG(LogAesirWarden, Display, TEXT("ALICE_ROUTE_HINT: %s"), *Marker->GetName());
				}
			}
		}
		if (Nearby)
		{
			RouteText->SetText(Hint);
			UE_LOG(LogAesirWarden, Display, TEXT("Route hint: marker=%s text=%s"),
				*Nearby->GetName(), *Hint.ToString());
		}
	}
	const double Age = Now - MarkerEnteredAt;
	const bool bShow = Nearby && Age < 5.0 && CombatCalloutTimeRemaining <= 0.0f;
	const ESlateVisibility HintVisibility = bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
	if (Panel->GetVisibility() != HintVisibility) Panel->SetVisibility(HintVisibility);
	// Turning updates the direction without restarting the five-second hint.
	if (bShow && Nearby == FlowDirector.Get() && !RouteText->GetText().EqualTo(Hint))
		RouteText->SetText(Hint);
	if (bShow) Panel->SetRenderOpacity(FMath::Clamp(FMath::Min(Age / 0.3, (5.0 - Age) / 0.5), 0.0, 1.0));
}

void UAesirCombatHUDWidget::HandlePlayerAttributeChanged(const FOnAttributeChangeData& Data)
{
	RefreshPlayerVitals();
}

void UAesirCombatHUDWidget::HandleBossAttributeChanged(const FOnAttributeChangeData& Data)
{
	RefreshBossVitals();
}

void UAesirCombatHUDWidget::RefreshPlayerVitals()
{
	UAbilitySystemComponent* ASC = PlayerASC.Get();
	const bool bHasHealth = AesirHUD::HasHealth(ASC);
	const float Health = bHasHealth ? ASC->GetNumericAttribute(UAesirAttributeSet::GetHealthAttribute()) : 0.0f;
	const float Maximum = bHasHealth ? ASC->GetNumericAttribute(UAesirAttributeSet::GetMaxHealthAttribute()) : 0.0f;
	const float Ratio = SafeRatio(Health, Maximum);
	const bool bNewHealth = !bHealthInitialized || Health != LastHealth || Maximum != LastMaxHealth;
	if (!bHealthInitialized || Ratio >= HealthTrailRatio || Ratio > LastHealthRatio)
	{
		HealthTrailRatio = Ratio;
		HealthTrailDelay = 0.0f;
		bHealthInitialized = true;
	}
	else if (Ratio < LastHealthRatio)
	{
		HealthTrailDelay = 0.35f;
	}
	LastHealthRatio = Ratio;
	LastHealth = Health;
	LastMaxHealth = Maximum;
	if (PlayerHealthBar && PlayerHealthBar->GetPercent() != Ratio)
	{
		PlayerHealthBar->SetPercent(Ratio);
	}
	if (PlayerHealthTrail && PlayerHealthTrail->GetPercent() != HealthTrailRatio) PlayerHealthTrail->SetPercent(HealthTrailRatio);
	if (HealthValueText && bNewHealth) HealthValueText->SetText(AesirHUD::VitalsText(Health, Maximum));
	const bool bHasGuard = ASC && ASC->HasAttributeSetForAttribute(UAesirPlayerAttributeSet::GetGuardPressureAttribute());
	const float Guard = bHasGuard ? ASC->GetNumericAttribute(UAesirPlayerAttributeSet::GetGuardPressureAttribute()) : 0.0f;
	const float MaxGuard = bHasGuard ? ASC->GetNumericAttribute(UAesirPlayerAttributeSet::GetMaxGuardPressureAttribute()) : 0.0f;
	static const FGameplayTag BrokenTag = FGameplayTag::RequestGameplayTag(TEXT("state.guard_broken"), false);
	const bool bBroken = ASC && BrokenTag.IsValid() && ASC->HasMatchingGameplayTag(BrokenTag);
	const float Pressure = bBroken ? 1.0f : SafeRatio(Guard, MaxGuard);
	const bool bNearBreak = Pressure >= 0.75f;
	const FLinearColor Fill = bBroken ? BrokenGuardColor : bNearBreak ? AesirHUD::Danger : GuardColor;
	if (GuardPressureBar)
	{
		if (GuardPressureBar->GetPercent() != Pressure) GuardPressureBar->SetPercent(Pressure);
		if (GuardPressureBar->GetFillColorAndOpacity() != Fill) GuardPressureBar->SetFillColorAndOpacity(Fill);
	}
	if (GuardStateText)
	{
		const FText State = bBroken ? LOCTEXT("GuardBroken", "已破防") : bNearBreak
			? LOCTEXT("GuardNearBreak", "防御压力 · 即将破防") : LOCTEXT("GuardPressure", "防御压力");
		const FSlateColor Color(bBroken || bNearBreak ? AesirHUD::Danger : AesirHUD::Ivory);
		if (!GuardStateText->GetText().IdenticalTo(State)) GuardStateText->SetText(State);
		if (GuardStateText->GetColorAndOpacity() != Color) GuardStateText->SetColorAndOpacity(Color);
	}
}

void UAesirCombatHUDWidget::RefreshBossVitals()
{
	const bool bAlive = AesirHUD::IsLiveBoss(DisplayedBoss.Get(), GetWorld());
	const ESlateVisibility BossVisibility = bAlive ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
	if (CachedBossPanel && CachedBossPanel->GetVisibility() != BossVisibility) CachedBossPanel->SetVisibility(BossVisibility);
	if (!bAlive)
	{
		if (!DisplayedBoss.IsExplicitlyNull()) UnbindBoss();
		if (BossHealthBar && BossHealthBar->GetPercent() != 0.0f) BossHealthBar->SetPercent(0.0f);
		return;
	}
	if (BossHealthBar)
	{
		const float Ratio = SafeRatio(BossASC->GetNumericAttribute(UAesirAttributeSet::GetHealthAttribute()),
			BossASC->GetNumericAttribute(UAesirAttributeSet::GetMaxHealthAttribute()));
		if (BossHealthBar->GetPercent() != Ratio) BossHealthBar->SetPercent(Ratio);
	}
	if (BossNameText)
	{
		const auto* Pawn = Cast<APawn>(DisplayedBoss.Get());
		const auto* AI = Pawn ? Cast<AAesirBossAIController>(Pawn->GetController()) : nullptr;
		const auto* Actions = AI ? AI->GetBossActionComponent() : nullptr;
		FText Name = bBossPinned && !PinnedBossName.IsEmpty() ? PinnedBossName : LOCTEXT("Boss", "首领");
		if (Actions && Actions->IsPhaseTwo())
			Name = FText::Format(LOCTEXT("BossPhaseTwo", "{0}  ·  第二阶段"), Name);
		if (!BossNameText->GetText().EqualTo(Name)) BossNameText->SetText(Name);
	}
	RefreshBossPoise();
	RefreshBossOpportunity();
}

void UAesirCombatHUDWidget::RefreshBossOpportunity()
{
	// The attack warning owns this row until its notify ends. In particular,
	// don't replace a return cut with a low-health execution hint.
	if (bBossTelegraphActive || !BossTelegraphText.IsValid()) return;
	const auto* Boss = Cast<AAesirEnemyCharacter>(DisplayedBoss.Get());
	const auto* Combat = BossCombat.Get();
	const auto* Poise = Boss ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
	const float Remaining = Poise ? Poise->GetCounterWindowRemaining() : 0.f;
	const bool bThreat = Combat && (Combat->IsDamageWindowActive() ||
		(Combat->IsAttacking() && !(Poise && Poise->IsInCounterRecovery())));
	if (!Boss || bThreat || Boss->IsDodging() || Boss->IsDefending() ||
		(BossASC.IsValid() && BossASC->HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable)))
	{
		HideBossPrompt();
		return;
	}

	const bool bFinish = UAesirCombatComponent::IsExecutionTarget(Boss);
	if (Remaining > 0.f)
	{
		// Round up to the next tenth so a live window never shows 0.0.
		FNumberFormattingOptions Format;
		Format.SetMinimumFractionalDigits(1).SetMaximumFractionalDigits(1);
		const FText Time = FText::AsNumber(FMath::CeilToInt(Remaining * 10.f) / 10.0, &Format);
		SetBossPrompt(FText::Format(bFinish
			? LOCTEXT("TimedFinisher", "破绽 · 重击处决　{0} 秒")
			: LOCTEXT("TimedCounter", "破绽 · 首击双倍削韧　{0} 秒"), Time),
			bFinish ? AesirHUD::Amber : AesirHUD::Frost);
	}
	else if (bFinish)
	{
		SetBossPrompt(LOCTEXT("FinishAvailable", "重击命中可处决"), AesirHUD::Amber);
	}
	else
	{
		HideBossPrompt();
	}
}

void UAesirCombatHUDWidget::RefreshBossPoise()
{
	UProgressBar* Bar = BossPoiseBar.Get();
	UTextBlock* Label = BossPoiseText.Get();
	if (!Bar || !Label) return;

	AActor* Boss = DisplayedBoss.Get();
	const auto* Poise = Boss ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
	const bool bShow = IsValid(Poise) && FMath::IsFinite(Poise->GetMaxPoise()) && Poise->GetMaxPoise() > 0.0f &&
		FMath::IsFinite(Poise->GetCurrentPoise());
	const ESlateVisibility PoiseVisibility = bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
	if (Bar->GetVisibility() != PoiseVisibility) Bar->SetVisibility(PoiseVisibility);
	if (Label->GetVisibility() != PoiseVisibility) Label->SetVisibility(PoiseVisibility);
	if (UWidget* Divider = BossDivider.Get())
	{
		const ESlateVisibility Ornament = Boss && !bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
		if (Divider->GetVisibility() != Ornament) Divider->SetVisibility(Ornament);
	}
	const float Ratio = bShow ? SafeRatio(Poise->GetCurrentPoise(), Poise->GetMaxPoise()) : 0.0f;
	if (Bar->GetPercent() != Ratio) Bar->SetPercent(Ratio);
	if (!bShow)
	{
		if (!Label->GetText().IsEmpty()) Label->SetText(FText::GetEmpty());
		return;
	}

	const bool bBroken = Poise->IsBroken();
	const FText State = bBroken ? LOCTEXT("BossPoiseBroken", "已破韧") : LOCTEXT("BossPoise", "韧性");
	if (!Label->GetText().IdenticalTo(State))
	{
		Label->SetText(State);
		Label->SetColorAndOpacity(FSlateColor(bBroken ? AesirHUD::Danger : AesirHUD::Amber));
		// A broken target has zero fill. Color the exposed track to keep the break visible.
		FProgressBarStyle Style;
		Style.BackgroundImage.DrawAs = ESlateBrushDrawType::Image;
		Style.BackgroundImage.TintColor = FSlateColor(bBroken ? FLinearColor(0.66f, 0.12f, 0.055f, 0.88f)
			: AesirHUD::Night);
		Style.FillImage.DrawAs = ESlateBrushDrawType::Image;
		Style.FillImage.TintColor = FSlateColor(FLinearColor::White);
		Bar->SetWidgetStyle(Style);
	}
}

void UAesirCombatHUDWidget::NativeTick(const FGeometry& MyGeometry, float DeltaSeconds)
{
	Super::NativeTick(MyGeometry, DeltaSeconds);
	if (auto Guide = SkillGuide.Pin(); Guide && HealthValueText)
	{
		auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
		const auto Phase = FlowDirector.IsValid() ? FlowDirector->GetFlowState() : EAesirLevelFlowState::Exploration;
		const bool bGameplay = (Phase == EAesirLevelFlowState::Exploration || Phase == EAesirLevelFlowState::BossCombat)
			&& LastHealth > 0.f && PC && PC->GetPawn() && !PC->IsPaused() && !PC->IsCompanionChatOpen();
		Guide->Update(bGameplay ? PC : nullptr, RouteLesson.Get(), HealthValueText->GetFont(), DeltaSeconds);
	}
	if (MessageStrip.IsValid())
	{
		// Use the scaled Slate geometry rather than physical pixels. Keep long
		// companion lines and multi-line combat callouts clear of the corners.
		const float Width = FMath::Clamp(float(MyGeometry.GetLocalSize().X) * .62f - 76.f, 240.f, 820.f);
		for (UTextBlock* Label : {DiscoveryText.Get(), CombatCalloutText.Get()})
		{
			if (Label && !FMath::IsNearlyEqual(Label->GetWrapTextAt(), Width)) Label->SetWrapTextAt(Width);
		}
	}
	if (PlayerHealthBar && PlayerHealthTrail && HealthTrailRatio != PlayerHealthBar->GetPercent())
	{
		HealthTrailDelay = FMath::Max(0.0f, HealthTrailDelay - DeltaSeconds);
		if (HealthTrailDelay <= 0.0f)
		{
			HealthTrailRatio = FMath::FInterpConstantTo(HealthTrailRatio, PlayerHealthBar->GetPercent(), DeltaSeconds, 0.65f);
			PlayerHealthTrail->SetPercent(HealthTrailRatio);
		}
	}

	if (UTextBlock* Callout = CombatCalloutText.Get(); IsValid(Callout) && CombatCalloutTimeRemaining > 0.0f)
	{
		CombatCalloutTimeRemaining = FMath::Max(0.0f, CombatCalloutTimeRemaining - DeltaSeconds);
		UWidget* Surface = MessageStrip.IsValid() ? static_cast<UWidget*>(MessageStrip.Get()) : Callout;
		Surface->SetRenderOpacity(FMath::Clamp(CombatCalloutTimeRemaining / 0.25f, 0.0f, 1.0f));
		if (CombatCalloutTimeRemaining <= 0.0f)
		{
			Callout->SetVisibility(ESlateVisibility::Collapsed);
			if (MessageStrip.IsValid()) MessageStrip->SetVisibility(ESlateVisibility::Collapsed);
		}
	}
}

void UAesirCombatHUDWidget::HandleBossTelegraphStarted(
	EAesirAttackType AttackType, EAesirGuardInteraction GuardInteraction)
{
	bBossTelegraphActive = true;
	const auto* Pawn = Cast<APawn>(DisplayedBoss.Get());
	const auto* AI = Pawn ? Cast<AAesirBossAIController>(Pawn->GetController()) : nullptr;
	const auto* Actions = AI ? AI->GetBossActionComponent() : nullptr;
	const bool bFollow = Actions && Actions->IsStartingFollowThrough();
	FText Instruction;
	FLinearColor Color;
	switch (GuardInteraction)
	{
	case EAesirGuardInteraction::Unblockable:
		Instruction = LOCTEXT("UnblockableTelegraph", "不可格挡 · 闪避");
		Color = AesirHUD::Danger;
		break;
	case EAesirGuardInteraction::PerfectGuardRequired:
		Instruction = AttackType == EAesirAttackType::GapCloser
			? LOCTEXT("GapCloserTelegraph", "突进 · 精准格挡或闪避")
			: bFollow ? LOCTEXT("CleaveTelegraph", "劈斩 · 精准格挡或闪避")
			: LOCTEXT("HeavyTelegraph", "强攻 · 精准格挡或闪避");
		Color = AesirHUD::Amber;
		break;
	default:
		Instruction = bFollow ? LOCTEXT("ReversalTelegraph", "回斩 · 可格挡") : LOCTEXT("BlockableTelegraph", "可格挡");
		Color = AesirHUD::Steel;
		break;
	}
	SetBossPrompt(Instruction, Color);
}

void UAesirCombatHUDWidget::SetBossPrompt(const FText& Text, FLinearColor Color)
{
	UTextBlock* Telegraph = BossTelegraphText.Get();
	if (!Telegraph) return;
	if (!Telegraph->GetText().EqualTo(Text)) Telegraph->SetText(Text);
	if (Telegraph->GetColorAndOpacity() != FSlateColor(Color)) Telegraph->SetColorAndOpacity(FSlateColor(Color));
	Telegraph->SetVisibility(ESlateVisibility::HitTestInvisible);
	if (UBorder* Panel = BossTelegraphPanel.Get()) Panel->SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UAesirCombatHUDWidget::HandleBossTelegraphEnded()
{
	bBossTelegraphActive = false;
	HideBossPrompt();
}

void UAesirCombatHUDWidget::HideBossPrompt()
{
	if (UTextBlock* Telegraph = BossTelegraphText.Get(); IsValid(Telegraph))
	{
		Telegraph->SetVisibility(ESlateVisibility::Collapsed);
	}
	if (UBorder* Panel = BossTelegraphPanel.Get()) Panel->SetVisibility(ESlateVisibility::Collapsed);
}

void UAesirCombatHUDWidget::RefreshAliceStatus()
{
	UBorder* Panel = AlicePanel.Get();
	UTextBlock* Burst = AliceBurstText.Get();
	UTextBlock* Resource = AliceResourceText.Get();
	UProgressBar* Bar = AliceResourceBar.Get();
	if (!Panel || !Burst || !Resource || !Bar) return;

	const UWorld* World = GetWorld();
	const UGameInstance* Instance = World ? World->GetGameInstance() : nullptr;
	const UCompanionCombatSubsystem* Companion = Instance ? Instance->GetSubsystem<UCompanionCombatSubsystem>() : nullptr;
	const UAesirCompanionCombatComponent* Executor = Companion ? Companion->GetActiveCombatComponent() : nullptr;
	const FAesirExplosionHUDStatus Status = Executor ? Executor->GetExplosionHUDStatus() : FAesirExplosionHUDStatus{};
	const bool bShowAbility = Status.State != EAesirExplosionHUDState::Unavailable;
	const AAesirCombatPrototypePlayerController* Controller = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
	UTextBlock* PoiseBurst = AlicePoiseBurstText.Get();
	const bool bShowPoiseBurst = PoiseBurst && Companion && Controller &&
		Controller->GetCompanionPoiseBurstKey().IsValid() && Companion->CanShowPoiseBurst();
	const ESlateVisibility PanelVisibility = (bShowAbility || bShowPoiseBurst)
		? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
	if (Panel->GetVisibility() != PanelVisibility) Panel->SetVisibility(PanelVisibility);
	if (PoiseBurst)
	{
		const ESlateVisibility PoiseBurstVisibility = bShowPoiseBurst ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
		if (PoiseBurst->GetVisibility() != PoiseBurstVisibility) PoiseBurst->SetVisibility(PoiseBurstVisibility);
		if (bShowPoiseBurst)
		{
			const FText State = Companion->GetPoiseBurstStatus();
			const FText Label = FText::Format(LOCTEXT("AlicePoiseBurstKey", "[{0}] {1}"),
				Controller->GetCompanionPoiseBurstKey().GetDisplayName(),
				State.IsEmpty() ? LOCTEXT("AlicePoiseBurstReady", "预备破韧爆破") : State);
			if (!PoiseBurst->GetText().EqualTo(Label)) PoiseBurst->SetText(Label);
			const FSlateColor Color(State.IsEmpty() ? AesirHUD::Steel : AesirHUD::Amber);
			if (PoiseBurst->GetColorAndOpacity() != Color) PoiseBurst->SetColorAndOpacity(Color);
		}
	}
	const ESlateVisibility AbilityVisibility = bShowAbility ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
	if (Burst->GetVisibility() != AbilityVisibility) Burst->SetVisibility(AbilityVisibility);
	if (Resource->GetVisibility() != AbilityVisibility) Resource->SetVisibility(AbilityVisibility);
	if (USizeBox* Track = Cast<USizeBox>(Bar->GetParent()))
	{
		if (Track->GetVisibility() != AbilityVisibility) Track->SetVisibility(AbilityVisibility);
	}
	if (!bShowAbility) return;

	const float Ratio = SafeRatio(Status.Resource, Status.MaxResource);
	if (Bar->GetPercent() != Ratio) Bar->SetPercent(Ratio);
	const int32 CurrentResource = FMath::FloorToInt(Status.Resource);
	const int32 MaxResource = FMath::FloorToInt(Status.MaxResource);
	if (CurrentResource != DisplayedAliceResource || MaxResource != DisplayedAliceMaxResource)
	{
		DisplayedAliceResource = CurrentResource;
		DisplayedAliceMaxResource = MaxResource;
		Resource->SetText(FText::Format(LOCTEXT("AliceResource", "资源 · {0}"), AesirHUD::VitalsText(CurrentResource, MaxResource)));
	}

	const int32 Cooldown = FMath::CeilToInt(Status.CooldownRemaining * 10.0f);
	if (DisplayedAliceState.IsSet() && DisplayedAliceState.GetValue() == Status.State && DisplayedAliceCooldown == Cooldown) return;
	DisplayedAliceState = Status.State;
	DisplayedAliceCooldown = Cooldown;

	FText StateText;
	FLinearColor Color = AesirHUD::Ivory;
	switch (Status.State)
	{
	case EAesirExplosionHUDState::Ready:
		StateText = LOCTEXT("AliceReady", "就绪");
		Color = AesirHUD::Steel;
		break;
	case EAesirExplosionHUDState::Casting:
		StateText = LOCTEXT("AliceCasting", "施放中");
		break;
	case EAesirExplosionHUDState::Cooldown:
	{
		FNumberFormattingOptions Format;
		Format.SetMinimumFractionalDigits(1).SetMaximumFractionalDigits(1);
		StateText = FText::Format(LOCTEXT("AliceCooldown", "冷却 {0} 秒"), FText::AsNumber(Cooldown * 0.1f, &Format));
		Color = AesirHUD::Amber;
		break;
	}
	case EAesirExplosionHUDState::InsufficientResource:
		StateText = LOCTEXT("AliceLowResource", "资源不足");
		Color = AesirHUD::Danger;
		break;
	default:
		StateText = LOCTEXT("AliceBlocked", "暂不可用");
		break;
	}
	Burst->SetText(FText::Format(LOCTEXT("AliceExplosion", "Alice 爆炸 · {0}"), StateText));
	Burst->SetColorAndOpacity(FSlateColor(Color));
}

void UAesirCombatHUDWidget::HandleCombatCallout(const FText& CalloutText, FLinearColor Color, float Duration)
{
	UTextBlock* Callout = CombatCalloutText.Get();
	if (!IsValid(Callout) || CalloutText.IsEmpty() || !FMath::IsFinite(Duration) || Duration <= 0.0f)
	{
		return;
	}

	// This notification is now persistent on the boss row. Keep the center
	// clear for perfect guard/evade feedback, regardless of display language.
	static const FTextId ReadyId{FTextKey(TEXT("AesirCombatFeedback")), FTextKey(TEXT("ExecutionReady"))};
	if (DisplayedBoss.IsValid() && BossTelegraphText.IsValid() && FTextInspector::GetTextId(CalloutText) == ReadyId)
		return;

	if (DiscoveryText.IsValid()) DiscoveryText->SetVisibility(ESlateVisibility::Collapsed);
	if (MessageStrip.IsValid())
	{
		MessageStrip->SetRenderOpacity(1.f);
		MessageStrip->SetVisibility(ESlateVisibility::HitTestInvisible);
	}
	Callout->SetText(CalloutText);
	Callout->SetColorAndOpacity(FSlateColor(Color));
	Callout->SetRenderOpacity(1.0f);
	Callout->SetVisibility(ESlateVisibility::HitTestInvisible);
	CombatCalloutTimeRemaining = Duration;
}

void UAesirCombatHUDWidget::RebuildAbilitySlots()
{
	if (!AbilityPanel || !WidgetTree || bAbilitySlotsBuilt) return;
	bAbilitySlotsBuilt = true;
	AbilityPanel->ClearChildren();
	AbilitySlots.Reserve(AbilityEntries.Num());
	UFont* Font = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
	UTexture2D* Frame = LoadObject<UTexture2D>(nullptr,
		TEXT("/Game/Aesir/UI/Art/Kenney/FantasyUIBorders/Double/Border/T_KUI_panel_border_002.T_KUI_panel_border_002"), nullptr, LOAD_NoWarn);
	for (int32 Index = 0; Index < AbilityEntries.Num(); ++Index)
	{
		const FAesirHUDAbilityEntry& Entry = AbilityEntries[Index];
		auto Name = [Index](const TCHAR* Part) { return FName(*FString::Printf(TEXT("Ability_%d_%s"), Index, Part)); };
		UVerticalBox* Column = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), Name(TEXT("Column")));
		AbilityPanel->AddChildToHorizontalBox(Column)->SetPadding(FMargin(8.0f, 0.0f));
		USizeBox* Size = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), Name(TEXT("Size")));
		Size->SetWidthOverride(64.0f);
		Size->SetHeightOverride(64.0f);
		Column->AddChildToVerticalBox(Size);
		UOverlay* Overlay = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), Name(TEXT("Overlay")));
		Size->SetContent(Overlay);
		UImage* Icon = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(), Name(TEXT("Icon")));
		Icon->SetBrushFromTexture(Entry.Icon);
		Icon->SetColorAndOpacity(FLinearColor(0.96f, 0.91f, 0.79f));
		UOverlaySlot* IconSlot = Overlay->AddChildToOverlay(Icon);
		IconSlot->SetHorizontalAlignment(HAlign_Fill);
		IconSlot->SetVerticalAlignment(VAlign_Fill);
		IconSlot->SetPadding(FMargin(12.0f));
		UProgressBar* Shade = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass(), Name(TEXT("Cooldown")));
		FProgressBarStyle Style;
		Style.BackgroundImage.DrawAs = ESlateBrushDrawType::NoDrawType;
		Style.FillImage.DrawAs = ESlateBrushDrawType::Image;
		Style.FillImage.TintColor = FSlateColor(FLinearColor::White);
		Shade->SetWidgetStyle(Style);
		Shade->SetBarFillType(EProgressBarFillType::BottomToTop);
		Shade->SetBarFillStyle(EProgressBarFillStyle::Scale);
		Shade->SetFillColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.7f));
		Shade->SetBorderPadding(FVector2D::ZeroVector);
		UOverlaySlot* ShadeSlot = Overlay->AddChildToOverlay(Shade);
		ShadeSlot->SetHorizontalAlignment(HAlign_Fill);
		ShadeSlot->SetVerticalAlignment(VAlign_Fill);
		ShadeSlot->SetPadding(FMargin(5.0f));
		UImage* Border = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(), Name(TEXT("Frame")));
		FSlateBrush Brush;
		Brush.SetResourceObject(Frame);
		Brush.DrawAs = Frame ? ESlateBrushDrawType::Box : ESlateBrushDrawType::NoDrawType;
		Brush.Margin = FMargin(0.25f);
		Brush.TintColor = FSlateColor(FLinearColor(0.73f, 0.55f, 0.28f, 0.8f));
		Border->SetBrush(Brush);
		UOverlaySlot* BorderSlot = Overlay->AddChildToOverlay(Border);
		BorderSlot->SetHorizontalAlignment(HAlign_Fill);
		BorderSlot->SetVerticalAlignment(VAlign_Fill);
		auto MakeLabel = [this, Font](FName WidgetName, FText Text, int32 PointSize)
		{
			UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), WidgetName);
			Label->SetText(Text);
			if (Font) Label->SetFont(FSlateFontInfo(Font, PointSize, TEXT("Regular")));
			Label->SetColorAndOpacity(FSlateColor(FLinearColor(0.96f, 0.91f, 0.79f)));
			Label->SetJustification(ETextJustify::Center);
			Label->SetShadowOffset(FVector2D(1.0f, 1.0f));
			return Label;
		};
		UTextBlock* Time = MakeLabel(Name(TEXT("Time")), FText::GetEmpty(), 24);
		AbilitySlots.Add({Shade, Time, 0});
		UOverlaySlot* TimeSlot = Overlay->AddChildToOverlay(Time);
		TimeSlot->SetHorizontalAlignment(HAlign_Center);
		TimeSlot->SetVerticalAlignment(VAlign_Center);
		Column->AddChildToVerticalBox(MakeLabel(Name(TEXT("Key")), Entry.InputHint, 16));
		Column->AddChildToVerticalBox(MakeLabel(Name(TEXT("Label")), Entry.Label, 16));
	}
}

void UAesirCombatHUDWidget::RefreshAbilitySlots()
{
	if (!AbilityPanel) return;
	UAbilitySystemComponent* ASC = PlayerASC.Get();
	const ESlateVisibility AbilityVisibility = ASC && !AbilitySlots.IsEmpty() ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed;
	if (AbilityPanel->GetVisibility() != AbilityVisibility) AbilityPanel->SetVisibility(AbilityVisibility);
	for (int32 Index = 0; Index < AbilitySlots.Num(); ++Index)
	{
		const FGameplayTag Tag = AbilityEntries[Index].CooldownTag;
		float Remaining = 0.0f;
		float Duration = 0.0f;
		bool bIndefinite = false;
		if (ASC && Tag.IsValid())
		{
			const FGameplayEffectQuery Query = FGameplayEffectQuery::MakeQuery_MatchAnyOwningTags(FGameplayTagContainer(Tag));
			for (const TPair<float, float>& Effect : ASC->GetActiveEffectsTimeRemainingAndDuration(Query))
			{
				bIndefinite |= Effect.Key < 0.0f;
				if (Effect.Key > Remaining) { Remaining = Effect.Key; Duration = Effect.Value; }
			}
			// Loose cooldown tags can block activation without supplying an expiry.
			bIndefinite |= Remaining <= 0.0f && ASC->HasMatchingGameplayTag(Tag);
		}
		FAbilitySlot& AbilitySlot = AbilitySlots[Index];
		const float Ratio = bIndefinite ? 1.0f : SafeRatio(Remaining, Duration);
		if (UProgressBar* Shade = AbilitySlot.Shade.Get(); Shade && Shade->GetPercent() != Ratio)
		{
			Shade->SetPercent(Ratio);
		}
		const int32 Seconds = bIndefinite ? INDEX_NONE : FMath::CeilToInt(Remaining);
		if (UTextBlock* Time = AbilitySlot.Time.Get(); Time && AbilitySlot.DisplayedSeconds != Seconds)
		{
			AbilitySlot.DisplayedSeconds = Seconds;
			Time->SetText(bIndefinite ? LOCTEXT("UnknownCooldown", "…") : Seconds > 0 ? FText::AsNumber(Seconds) : FText::GetEmpty());
		}
	}
}

#undef LOCTEXT_NAMESPACE
