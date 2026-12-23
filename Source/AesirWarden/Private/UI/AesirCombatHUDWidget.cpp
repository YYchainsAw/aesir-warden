// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/AesirCombatHUDWidget.h"
#include "UI/SAesirSkillGuide.h"
#include "Widgets/SOverlay.h"
#include "UI/AesirDialoguePanel.h"
#include "Services/Companion/CompanionChatSubsystem.h"

#include "Abilities/AesirAttributeSet.h"
#include "Abilities/AesirPlayerAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "AI/Boss/AesirBossAIController.h"
#include "AI/Companion/AesirCompanionAIController.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Characters/Enemy/AesirEnemyCharacter.h"
#include "Tags/AesirGameplayTags.h"
#include "Blueprint/WidgetTree.h"
#include "Combat/AesirCombatComponent.h"
#include "Combat/AesirCombatFeedbackSubsystem.h"
#include "Combat/AesirHealthComponent.h"
#include "Combat/AesirPoiseComponent.h"
#include "Combat/AesirTargetingComponent.h"
#include "Components/Border.h"
#include "Containers/StringConv.h"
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
	GuardIcon = Cast<UImage>(GetWidgetFromName(TEXT("Img_Guard")));
	CachedBossPanel = GetWidgetFromName(TEXT("BossPanel"));
	BossHealthBar = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_BossHealth")));
	BossNameText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_BossName")));
	BossDivider = GetWidgetFromName(TEXT("Img_BossDivider"));
	BossPoiseBar = Cast<UProgressBar>(GetWidgetFromName(TEXT("PB_BossPoise")));
	AbilityPanel = Cast<UHorizontalBox>(GetWidgetFromName(TEXT("HB_Abilities")));
	MessageStrip = Cast<UBorder>(GetWidgetFromName(TEXT("HUDMessageStrip")));
	Dialogue = Cast<UAesirDialoguePanel>(GetWidgetFromName(TEXT("AliceDialogue")));
	DialogueLine = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_AliceLine")));
	DialoguePrompt = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_AliceAction")));
	RoutePanel = GetWidgetFromName(TEXT("RouteHintPanel"));
	RouteText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_RouteHint")));
	CombatCalloutText = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_CombatCallout")));
	// Older widget blueprints may still contain these readouts.
	for (const TCHAR* Name : {TEXT("Txt_GuardState"), TEXT("Txt_BossPoiseState"), TEXT("BossTelegraphPanel"),
		TEXT("Txt_BossTelegraph"), TEXT("AliceCombatPanel"), TEXT("Txt_AliceBurstState"),
		TEXT("Txt_AlicePoiseBurst"), TEXT("PB_AliceResource"), TEXT("Txt_AliceResource")})
	{
		if (auto* Legacy = GetWidgetFromName(Name)) Legacy->SetVisibility(ESlateVisibility::Collapsed);
	}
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

	auto Icon = [this](UCanvasPanel* Parent, FName Name, const TCHAR* Asset, FVector2D Position,
		double Size, FLinearColor Tint) -> UImage*
	{
		if (auto* Existing = Cast<UImage>(GetWidgetFromName(Name))) return Existing;
		auto* Texture = LoadObject<UTexture2D>(nullptr, Asset);
		if (!Texture) return nullptr;
		auto* Image = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(), Name);
		Image->SetBrushFromTexture(Texture);
		Image->SetColorAndOpacity(Tint);
		Image->SetVisibility(ESlateVisibility::Collapsed);
		auto* Slot = Parent->AddChildToCanvas(Image);
		Slot->SetPosition(Position);
		Slot->SetSize(FVector2D(Size, Size));
		return Image;
	};
	// Align the thin poise track with the inset of the existing health frame.
	auto* BossCanvas = Cast<UCanvasPanel>(CachedBossPanel.Get());
	auto* HealthFrame = GetWidgetFromName(TEXT("BossHealthFrame"));
	auto* HealthSlot = HealthFrame ? Cast<UCanvasPanelSlot>(HealthFrame->Slot) : nullptr;
	auto* BossSlot = BossCanvas ? Cast<UCanvasPanelSlot>(BossCanvas->Slot) : nullptr;
	if (BossSlot && HealthSlot && HealthFrame->GetParent() == BossCanvas && HealthSlot->GetSize().X > 80.)
	{
		const FVector2D Row = HealthSlot->GetPosition() + FVector2D(10., HealthSlot->GetSize().Y + 5.);
		if (!BossPoiseBar.IsValid())
		{
			auto* Bar = WidgetTree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass(), TEXT("PB_BossPoise"));
			Bar->SetBarFillStyle(EProgressBarFillStyle::Scale);
			Bar->SetBorderPadding(FVector2D::ZeroVector);
			Bar->SetVisibility(ESlateVisibility::Collapsed);
			BossCanvas->AddChildToCanvas(Bar);
			BossPoiseBar = Bar;
		}
		if (auto* BarSlot = Cast<UCanvasPanelSlot>(BossPoiseBar->Slot))
		{
			BarSlot->SetPosition(Row);
			BarSlot->SetSize(FVector2D(HealthSlot->GetSize().X - 20., 5.));
		}
		const FVector2D PanelSize = BossSlot->GetSize();
		BossSlot->SetSize(FVector2D(PanelSize.X, FMath::Max(PanelSize.Y, Row.Y + 5.)));

		// Only one cue at a time, level with the frame rather than over the fight.
		const FVector2D Cue = HealthSlot->GetPosition() + FVector2D(-49., HealthSlot->GetSize().Y * .5 - 19.);
		ParryIcon = Icon(BossCanvas, TEXT("Img_Parry"), TEXT("/Game/Aesir/UI/Art/Emberhold/T_EH_shield.T_EH_shield"), Cue, 38., AesirHUD::Amber);
		DodgeIcon = Icon(BossCanvas, TEXT("Img_Dodge"), TEXT("/Game/Aesir/UI/Art/Emberhold/T_EH_lightning.T_EH_lightning"), Cue, 38., FLinearColor(1.f,.13f,.055f));
		ExecutionIcon = Icon(BossCanvas, TEXT("Img_Execute"), TEXT("/Game/Aesir/UI/Art/Emberhold/T_EH_sword.T_EH_sword"), Cue, 38., AesirHUD::Amber);
	}
	if (auto* PlayerCanvas = Cast<UCanvasPanel>(GetWidgetFromName(TEXT("PlayerVitals"))))
	{
		auto* Frame = GetWidgetFromName(TEXT("GuardPressureFrame"));
		auto* GuardSlot = Frame ? Cast<UCanvasPanelSlot>(Frame->Slot) : nullptr;
		if (GuardSlot && Frame->GetParent() == PlayerCanvas)
		{
			const FVector2D Offset(GuardSlot->GetSize().X + 10., GuardSlot->GetSize().Y * .5 - 13.);
			BurstIndicator = Icon(PlayerCanvas, TEXT("Img_AliceOrder"), TEXT("/Game/Aesir/UI/Art/Emberhold/T_EH_lightning.T_EH_lightning"),
				GuardSlot->GetPosition() + Offset, 26., AesirHUD::Frost);
		}
	}
	if (!Dialogue.IsValid())
	{
		Dialogue = UAesirDialoguePanel::AddCaption(*WidgetTree, *RootCanvas, TEXT("Txt_AliceLine"));
		DialogueLine = Cast<UTextBlock>(GetWidgetFromName(TEXT("Txt_AliceLine")));
		auto* Prompt = CreateLabel(TEXT("Txt_AliceAction"), 18, ETextJustify::Left);
		Prompt->SetColorAndOpacity(FSlateColor(FLinearColor(.94f,.74f,.43f)));
		Prompt->SetWrapTextAt(400.f);
		Dialogue->AddChildToVerticalBox(Prompt)->SetPadding(FMargin(0,6,0,0));
		DialoguePrompt = Prompt;
	}
	if (!CombatCalloutText.IsValid())
	{
		UBorder* Strip = CreatePanel(TEXT("HUDMessageStrip"), FMargin(16.f, 10.f));
		UTextBlock* Callout = CreateLabel(TEXT("Txt_CombatCallout"), 24, ETextJustify::Center);
		Callout->SetWrapTextAt(820.f);
		Callout->SetVisibility(ESlateVisibility::Collapsed);
		CombatCalloutText = Callout;
		MessageStrip = Strip;
		FrameMessage(Strip, Callout);
		Place(Strip, FVector2D(0.5, 0.74), FVector2D(0.5, 0.5), FVector2D::ZeroVector);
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
	if (auto* GI = GetGameInstance())
		if (auto* Chat = GI->GetSubsystem<UCompanionChatSubsystem>())
			Chat->OnReplyReceived.AddUniqueDynamic(this, &ThisClass::HandleLateReply);
	RebuildAbilitySlots();
	RefreshHUDSources();
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().SetTimer(RefreshTimer, this, &UAesirCombatHUDWidget::RefreshHUDSources, 0.1f, true);
		if (UAesirCombatFeedbackSubsystem* Feedback = World->GetSubsystem<UAesirCombatFeedbackSubsystem>())
		{
			Feedback->OnAliceSpeech.AddUObject(this, &ThisClass::HandleAliceSpeech);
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
				Feedback->OnAliceSpeech.RemoveAll(this);
				Feedback->OnCombatCallout.Remove(CombatCalloutHandle);
			}
			CombatCalloutHandle.Reset();
		}
	}
	if (auto* GI = GetGameInstance())
		if (auto* Chat = GI->GetSubsystem<UCompanionChatSubsystem>())
			Chat->OnReplyReceived.RemoveDynamic(this, &ThisClass::HandleLateReply);
	SpeechRemaining = 0.f;
	RemainingReply.Reset();
	bCaptionRequested = false;
	RouteSpeech = SpokenLine = FText::GetEmpty();
	if (Dialogue.IsValid()) Dialogue->SetVisibility(ESlateVisibility::Collapsed);
	CombatCalloutTimeRemaining = 0.f;
	if (CombatCalloutText.IsValid()) CombatCalloutText->SetVisibility(ESlateVisibility::Collapsed);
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
	if (Boss && CombatCalloutTimeRemaining > 0.f)
	{
		CombatCalloutTimeRemaining = 0.f;
		if (MessageStrip.IsValid()) MessageStrip->SetVisibility(ESlateVisibility::Collapsed);
		if (CombatCalloutText.IsValid()) CombatCalloutText->SetVisibility(ESlateVisibility::Collapsed);
	}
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
	if (BurstIndicator.IsValid()) BurstIndicator->SetVisibility(ESlateVisibility::Collapsed);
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
	RefreshBurstIndicator();
	RefreshDialogue();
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

	const double Now = GetWorld()->GetTimeSeconds();
	// A tutorial callout can outlast the walk to the next sign. Defer the
	// entry decision until there is room for the hint and it is still relevant.
	if (Nearby != CurrentMarker.Get() && (!Nearby || CombatCalloutTimeRemaining <= 0.0f))
	{
		RouteSpeech = FText::GetEmpty();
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
					RouteSpeech = CompanionHint;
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
	if (!Nearby || Age >= 5.0) RouteSpeech = FText::GetEmpty();
	const bool bShow = RouteSpeech.IsEmpty() && Nearby && Age < 5.0 && CombatCalloutTimeRemaining <= 0.0f;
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
	if (GuardIcon)
	{
		GuardIcon->SetColorAndOpacity(bBroken || bNearBreak ? Fill : AesirHUD::Brass);
		GuardIcon->SetRenderScale(bBroken ? FVector2D(1.3, 1.3) : FVector2D(1., 1.));
	}
	// Keep the exact amount for the same critical threshold as Alice's low-health warning.
	if (HealthValueText)
		HealthValueText->SetVisibility(Ratio > 0.f && Ratio <= .30f ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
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
		const FText Name = bBossPinned && !PinnedBossName.IsEmpty() ? PinnedBossName : LOCTEXT("Boss", "首领");
		if (!BossNameText->GetText().EqualTo(Name)) BossNameText->SetText(Name);
	}
	RefreshBossPoise();
	RefreshBossCue();
}

void UAesirCombatHUDWidget::SetBossCue(EBossCue Cue)
{
	if (Cue == ActiveCue) return;
	ActiveCue = Cue;
	auto Show = [Cue](UImage* Icon, EBossCue State)
	{
		if (Icon) Icon->SetVisibility(Cue == State ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	};
	Show(ParryIcon.Get(), EBossCue::Parry);
	Show(DodgeIcon.Get(), EBossCue::Dodge);
	Show(ExecutionIcon.Get(), EBossCue::Execute);
}

void UAesirCombatHUDWidget::RefreshBossCue()
{
	const auto* Boss = Cast<AAesirEnemyCharacter>(DisplayedBoss.Get());
	const auto* Combat = BossCombat.Get();
	const auto* Poise = Boss ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
	const bool bThreat = Combat && (Combat->IsDamageWindowActive() ||
		(Combat->IsAttacking() && !(Poise && Poise->IsInCounterRecovery())));
	const bool bOpening = Boss && !Telegraph.IsSet() && !bThreat && !Boss->IsDodging() && !Boss->IsDefending() &&
		BossASC.IsValid() && !BossASC->HasMatchingGameplayTag(AesirGameplayTags::State_Invulnerable);

	// Never invite a counter through a follow-up, even on a nearly defeated boss.
	EBossCue Cue = EBossCue::None;
	if (Telegraph.IsSet())
	{
		if (*Telegraph == EAesirGuardInteraction::Unblockable) Cue = EBossCue::Dodge;
		else if (*Telegraph == EAesirGuardInteraction::PerfectGuardRequired) Cue = EBossCue::Parry;
	}
	else if (bOpening && UAesirCombatComponent::IsExecutionTarget(Boss)) Cue = EBossCue::Execute;
	SetBossCue(Cue);

	if (auto* Bar = BossPoiseBar.Get())
	{
		const bool bCounter = bOpening && Poise && !Poise->IsBroken() && Poise->IsCounterWindowOpen();
		const FLinearColor Tint = bCounter ? AesirHUD::Frost : AesirHUD::Amber;
		if (Bar->GetFillColorAndOpacity() != Tint) Bar->SetFillColorAndOpacity(Tint);
		Bar->SetRenderScale(FVector2D(1., bCounter ? 1.6 : 1.));
	}
}

void UAesirCombatHUDWidget::RefreshBossPoise()
{
	auto* Bar = BossPoiseBar.Get();
	if (!Bar) return;
	AActor* Boss = DisplayedBoss.Get();
	const auto* Poise = Boss ? Boss->FindComponentByClass<UAesirPoiseComponent>() : nullptr;
	const bool bShow = IsValid(Poise) && FMath::IsFinite(Poise->GetMaxPoise()) && Poise->GetMaxPoise() > 0.f &&
		FMath::IsFinite(Poise->GetCurrentPoise());
	Bar->SetVisibility(bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	if (UWidget* Divider = BossDivider.Get())
		Divider->SetVisibility(Boss && !bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	const float Ratio = bShow ? SafeRatio(Poise->GetCurrentPoise(), Poise->GetMaxPoise()) : 0.f;
	if (Bar->GetPercent() != Ratio) Bar->SetPercent(Ratio);
	if (!bShow) return;

	const bool bBroken = Poise->IsBroken();
	if (!LastPoiseBroken.IsSet() || *LastPoiseBroken != bBroken)
	{
		LastPoiseBroken = bBroken;
		// A broken target has zero fill, so tint the exposed track.
		FProgressBarStyle Style;
		Style.BackgroundImage.DrawAs = ESlateBrushDrawType::Image;
		Style.BackgroundImage.TintColor = FSlateColor(bBroken ? FLinearColor(.66f, .12f, .055f, .88f) : AesirHUD::Night);
		Style.FillImage.DrawAs = ESlateBrushDrawType::Image;
		Style.FillImage.TintColor = FSlateColor(FLinearColor::White);
		Bar->SetWidgetStyle(Style);
	}
}

void UAesirCombatHUDWidget::NativeTick(const FGeometry& MyGeometry, float DeltaSeconds)
{
	Super::NativeTick(MyGeometry, DeltaSeconds);
	if (SpeechRemaining > 0.f)
	{
		SpeechRemaining = FMath::Max(0.f, SpeechRemaining - DeltaSeconds);
		if (SpeechRemaining <= 0.f)
		{
			if (!RemainingReply.IsEmpty()) ShowReplyPage();
			RefreshDialogue();
		}
	}
	auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
	// Chat and speech occupy exactly the same space. Hide speech before this
	// frame is painted, without waiting for the 100 ms route refresh.
	if (PC && PC->IsCompanionChatOpen() && Dialogue.IsValid() && Dialogue->IsVisible())
	{
		RefreshDialogue();
	}
	else if (Dialogue.IsValid() && Dialogue->IsVisible())
	{
		// Fade the compact caption independently of the bars. Entering chat bypasses the fade.
		const float Alpha = FMath::FInterpConstantTo(Dialogue->GetRenderOpacity(),
			bCaptionRequested ? 1.f : 0.f, DeltaSeconds, bCaptionRequested ? 7.f : 5.f);
		Dialogue->SetRenderOpacity(Alpha);
		if (!bCaptionRequested && Alpha <= 0.f) Dialogue->SetVisibility(ESlateVisibility::Collapsed);
	}
	// Fade only the HUD content so this widget keeps ticking through chat and combat handoff.
	if (UWidget* Content = GetRootWidget())
	{
		const float Target = PC && PC->IsCompanionChatOpen() ? 0.f : 1.f;
		if (Content->GetRenderOpacity() != Target)
			Content->SetRenderOpacity(FMath::FInterpConstantTo(Content->GetRenderOpacity(), Target, DeltaSeconds, 6.f));
	}
	if (auto Guide = SkillGuide.Pin(); Guide && HealthValueText)
	{
		const auto Phase = FlowDirector.IsValid() ? FlowDirector->GetFlowState() : EAesirLevelFlowState::Exploration;
		const bool bGameplay = (Phase == EAesirLevelFlowState::Exploration || Phase == EAesirLevelFlowState::BossCombat)
			&& LastHealth > 0.f && PC && PC->GetPawn() && !PC->IsPaused() && !PC->IsCompanionChatOpen();
		Guide->Update(bGameplay ? PC : nullptr, RouteLesson.Get(), HealthValueText->GetFont(), DeltaSeconds);
	}
	if (MessageStrip.IsValid())
	{
		const float Width = FMath::Clamp(float(MyGeometry.GetLocalSize().X) * .62f - 76.f, 240.f, 820.f);
		if (UTextBlock* Label = CombatCalloutText.Get())
		{
			if (!FMath::IsNearlyEqual(Label->GetWrapTextAt(), Width)) Label->SetWrapTextAt(Width);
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

void UAesirCombatHUDWidget::HandleBossTelegraphStarted(EAesirAttackType, EAesirGuardInteraction GuardInteraction)
{
	Telegraph = GuardInteraction;
	RefreshBossCue();
}

void UAesirCombatHUDWidget::HandleBossTelegraphEnded()
{
	Telegraph.Reset();
	RefreshBossCue();
}

void UAesirCombatHUDWidget::RefreshBurstIndicator()
{
	auto* Icon = BurstIndicator.Get();
	if (!Icon) return;
	auto* GI = GetGameInstance();
	const auto* Companion = GI ? GI->GetSubsystem<UCompanionCombatSubsystem>() : nullptr;
	const bool bPending = DisplayedBoss.IsValid() && Companion && Companion->IsPoiseBurstPending();
	Icon->SetVisibility(bPending ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
}

void UAesirCombatHUDWidget::HandleLateReply(const FCompanionChatReply& Reply)
{
	// Chat has its own scrollback. A late reply must fit in a small gameplay caption.
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
	if (Reply.CompanionId != TEXT("companion.alice") || Reply.ReplyText.IsEmpty() ||
		(PC && PC->IsCompanionChatOpen())) return;
	RemainingReply = Reply.ReplyText.Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\n"), TEXT(" ")).TrimStartAndEnd();
	if (RemainingReply.IsEmpty()) return;
	ShowReplyPage();
	RefreshDialogue();
}

void UAesirCombatHUDWidget::ShowReplyPage()
{
	constexpr int32 Limit = 40;
	int32 End = FMath::Min(RemainingReply.Len(), Limit);
	if (End < RemainingReply.Len())
	{
		// Prefer a natural pause; keep a UTF-16 pair together even on a hard wrap.
		int32 Pause = 0;
		for (int32 I = End - 1; I >= Limit / 2; --I)
		{
			if (FCString::Strchr(TEXT("。！？.!?"), RemainingReply[I]))
			{
				Pause = I + 1;
				break;
			}
			if (!Pause && FCString::Strchr(TEXT("；，、,; "), RemainingReply[I])) Pause = I + 1;
		}
		if (Pause) End = Pause;
		if (StringConv::IsHighSurrogate(RemainingReply[End - 1])) --End;
	}
	SpokenLine = FText::FromString(RemainingReply.Left(End).TrimEnd());
	SpeechRemaining = FMath::Clamp(End * .15f, 2.8f, 6.f);
	RemainingReply.RightChopInline(End);
	RemainingReply.TrimStartInline();
}

void UAesirCombatHUDWidget::HandleAliceSpeech(const FText& Line, float Duration)
{
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
	if (Line.IsEmpty() || !FMath::IsFinite(Duration) || Duration <= 0.f || (PC && PC->IsCompanionChatOpen())) return;
	RemainingReply.Reset();
	SpokenLine = Line;
	SpeechRemaining = Duration;
	RefreshDialogue();
}

void UAesirCombatHUDWidget::RefreshDialogue()
{
	if (!Dialogue.IsValid() || !DialogueLine.IsValid() || !DialoguePrompt.IsValid()) return;
	const auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer());
	if (PC && PC->IsCompanionChatOpen())
	{
		SpeechRemaining = 0.f;
		RemainingReply.Reset();
		bCaptionRequested = false;
		Dialogue->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	const auto* AI = RouteCompanion.IsValid() ? Cast<AAesirCompanionAIController>(RouteCompanion->GetController()) : nullptr;
	const bool bExploring = AI && PC && !DisplayedBoss.IsValid() && (!RouteLesson.IsValid() || !RouteLesson->IsActive()) &&
		FlowDirector.IsValid() && FlowDirector->GetFlowState() == EAesirLevelFlowState::Exploration;
	FText Line = SpeechRemaining > 0.f ? SpokenLine : FText::GetEmpty();
	FText Prompt;
	if (bExploring)
	{
		if (Line.IsEmpty()) Line = AI->GetDiscoveryLine().IsEmpty() ? RouteSpeech : AI->GetDiscoveryLine();
		Prompt = AI->GetDiscoveryPrompt();
		if (Line.IsEmpty() && Prompt.IsEmpty() && AI->CanGreetAlice())
			Prompt = LOCTEXT("AliceGreet", "H    和艾莉打招呼");
	}
	bCaptionRequested = !Line.IsEmpty() || !Prompt.IsEmpty();
	if (!bCaptionRequested) return;
	if (!Dialogue->IsVisible()) Dialogue->SetRenderOpacity(0.f);
	auto Show = [](UTextBlock* Label, const FText& Text)
	{
		if (!Label->GetText().EqualTo(Text)) Label->SetText(Text);
		Label->SetVisibility(Text.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
	};
	Show(DialogueLine.Get(), Line);
	Show(DialoguePrompt.Get(), Prompt);
	const bool bAbilities = AbilityPanel && AbilityPanel->IsVisible();
	Dialogue->SetClearance(bAbilities ? 120.f : 0.f);
	Dialogue->SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UAesirCombatHUDWidget::HandleCombatCallout(const FText& CalloutText, FLinearColor Color, float Duration)
{
	UTextBlock* Callout = CombatCalloutText.Get();
	if (!IsValid(Callout) || CalloutText.IsEmpty() || !FMath::IsFinite(Duration) || Duration <= 0.0f)
	{
		return;
	}

	// Route and tutorial messages must never obscure a boss fight.
	if (DisplayedBoss.IsValid()) return;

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
