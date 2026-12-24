// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/AesirCombatResultWidget.h"
#include "AesirWarden.h"
#include "Camera/PlayerCameraManager.h"
#include "UI/SAesirCampfireMenu.h"
#include "Audio/AesirEncounterAudioSubsystem.h"

#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateNoResource.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

TSharedRef<SWidget> UAesirCombatResultWidget::RebuildWidget()
{
	// A missing optional Blueprint still leaves a usable result page.
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		UCanvasPanel* Canvas = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("ResultRoot"));
		WidgetTree->RootWidget = Canvas;
		UVerticalBox* Actions = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("VerticalBox_Result"));
		UCanvasPanelSlot* Panel = Canvas->AddChildToCanvas(Actions);
		Panel->SetAnchors(FAnchors(0.5f));
		Panel->SetAlignment(FVector2D(0.5f));
		Panel->SetAutoSize(true);
		TXT_Result = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("TXT_Result"));
		TXT_Result->SetJustification(ETextJustify::Center);
		Actions->AddChildToVerticalBox(TXT_Result)->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 24.0f));
		auto AddAction = [this, Actions](FName Name, FText Text)
		{
			UButton* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
			UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>();
			Label->SetText(Text);
			Label->SetJustification(ETextJustify::Center);
			Button->SetContent(Label);
			Actions->AddChildToVerticalBox(Button)->SetPadding(FMargin(12.0f, 8.0f));
			return Button;
		};
		BTN_Restart = AddAction(TEXT("BTN_Restart"), NSLOCTEXT("AesirResult", "Retry", "重试"));
		BTN_ReturnToMenu = AddAction(TEXT("BTN_ReturnToMenu"), NSLOCTEXT("AesirResult", "ReturnToMenu", "返回菜单"));
		BTN_Quit = AddAction(TEXT("BTN_Quit"), NSLOCTEXT("AesirResult", "Quit", "退出游戏"));
	}
	// Insert before Slate builds the list so keyboard navigation and visual order agree.
	if (!IsDesignTime() && WidgetTree && BTN_Restart && !BTN_RestartFromBeginning.IsValid())
	{
		auto* Actions = Cast<UVerticalBox>(BTN_Restart->GetParent());
		const auto* RetryLabel = Cast<UTextBlock>(BTN_Restart->GetContent());
		if (Actions && RetryLabel)
		{
			BTN_RestartFromBeginning = WidgetTree->ConstructWidget<UButton>(
				UButton::StaticClass(), TEXT("BTN_RestartFromBeginning"));
			BTN_RestartFromBeginning->SetStyle(BTN_Restart->GetStyle());
			BTN_RestartFromBeginning->SetBackgroundColor(BTN_Restart->GetBackgroundColor());
			BTN_RestartFromBeginning->SetColorAndOpacity(BTN_Restart->GetColorAndOpacity());
			UTextBlock* Label = WidgetTree->ConstructWidget<UTextBlock>();
			Label->SetFont(RetryLabel->GetFont());
			Label->SetColorAndOpacity(RetryLabel->GetColorAndOpacity());
			Label->SetJustification(ETextJustify::Center);
			Label->SetText(NSLOCTEXT("AesirResult", "RestartFromBeginning", "从头开始"));
			BTN_RestartFromBeginning->SetContent(Label);
			BTN_RestartFromBeginning->SetVisibility(ESlateVisibility::Collapsed);
			Actions->InsertChildAt(Actions->GetChildIndex(BTN_Restart) + 1, BTN_RestartFromBeginning.Get(), BTN_Restart->Slot);
		}
	}

	// Insert before Slate builds the rows, even when the level Blueprint sets the result later.
	if (!IsDesignTime() && WidgetTree && BTN_Restart && !VictoryLogo.IsValid())
	{
		if (auto* Actions = Cast<UVerticalBox>(BTN_Restart->GetParent()))
		{
			VictoryLogo = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("VictoryLogo"));
			VictoryLogo->SetWidthOverride(480.f);
			VictoryLogo->SetHeightOverride(270.f);
			VictoryLogo->SetVisibility(ESlateVisibility::Collapsed);
			auto* LogoSlot = CastChecked<UVerticalBoxSlot>(Actions->InsertChildAt(0, VictoryLogo.Get()));
			LogoSlot->SetPadding(FMargin(0.f, 0.f, 0.f, 46.f));
		}
	}
	auto Contents = Super::RebuildWidget();
	if (!IsDesignTime() && DisplayedResult == EAesirMatchResult::Defeat)
	{
		auto Menu = SNew(SAesirCampfireMenu, WidgetTree.Get(), SAesirCampfireMenu::ELayout::Defeat)[Contents];
		DefeatMenu = Menu;
		return Menu;
	}
	return Contents;
}

void UAesirCombatResultWidget::NativeConstruct()
{
	Super::NativeConstruct();
	SetIsFocusable(true);
	SetColorAndOpacity(FLinearColor::White);
	SetRenderOpacity(1.0f);
	if (auto* Background = Cast<UBorder>(GetWidgetFromName(TEXT("Border_Background"))))
	{
		// The border colors the backdrop through its brush. Content must
		// retain its own colors so that the controls stay readable.
		Background->SetContentColorAndOpacity(FLinearColor::White);
	}
	if (BTN_Restart)
	{
		// The old WBP click opened L_AesirCombatTest. Native match routing owns
		// this action now; keeping that binding would trigger two level loads.
		BTN_Restart->OnClicked.Clear();
		BTN_Restart->OnClicked.AddUniqueDynamic(this, &UAesirCombatResultWidget::HandleRetry);
	}
	if (BTN_RestartFromBeginning.IsValid())
	{
		BTN_RestartFromBeginning->OnClicked.AddUniqueDynamic(this, &UAesirCombatResultWidget::HandleRestartFromBeginning);
	}
	if (BTN_ReturnToMenu)
	{
		BTN_ReturnToMenu->OnClicked.AddUniqueDynamic(this, &UAesirCombatResultWidget::HandleReturnToMenu);
	}
	if (BTN_Quit)
	{
		BTN_Quit->OnClicked.AddUniqueDynamic(this, &UAesirCombatResultWidget::HandleQuit);
	}
	RefreshResult();
}

void UAesirCombatResultWidget::StyleActions(UButton* FocusedButton)
{
	const FLinearColor Gold(0.91f, 0.65f, 0.28f);
	for (UButton* Button : {BTN_ReturnToMenu.Get(), BTN_Quit.Get()})
	{
		if (!Button) continue;
		const bool bFocused = Button == FocusedButton;
		FButtonStyle Style = Button->GetStyle();
		Style.Normal = Style.Disabled = FSlateNoResource();
		if (bFocused)
			Style.Normal = FSlateRoundedBoxBrush(FLinearColor(.95f, .61f, .18f, .08f),
				1.f, FLinearColor(.86f, .54f, .2f, .45f), 1.f);
		Style.Hovered = FSlateRoundedBoxBrush(FLinearColor(.95f, .61f, .18f, .13f), 1.f, Gold, 1.f);
		Style.Pressed = FSlateRoundedBoxBrush(FLinearColor(.95f, .61f, .18f, .22f), 1.f, Gold, 1.f);
		Style.NormalPadding = FMargin(0.f, 10.f);
		Style.PressedPadding = FMargin(0.f, 12.f, 0.f, 8.f);
		Button->SetStyle(Style);
		if (auto* Label = Cast<UTextBlock>(Button->GetContent()))
			Label->SetColorAndOpacity(FSlateColor(bFocused ? FLinearColor(1.f, .74f, .33f)
				: FLinearColor(.79f, .78f, .71f)));
	}
	LastFocusedAction = FocusedButton;
}

void UAesirCombatResultWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (DisplayedResult == EAesirMatchResult::Defeat)
	{
		AdvanceDefeat(InDeltaTime);
		return;
	}
	if (DisplayedResult != EAesirMatchResult::Victory) return;
	AdvanceVictory(InDeltaTime);
	// Slate's button hover style alone does not identify a keyboard or gamepad selection.
	UButton* Focused = nullptr;
	for (UButton* Button : {BTN_Restart.Get(), BTN_RestartFromBeginning.Get(), BTN_ReturnToMenu.Get(), BTN_Quit.Get()})
	{
		if (Button && Button->HasAnyUserFocus())
		{
			Focused = Button;
			break;
		}
	}
	if (Focused != LastFocusedAction.Get()) StyleActions(Focused);
}

void UAesirCombatResultWidget::NativeDestruct()
{
	if (BTN_Restart) { BTN_Restart->OnClicked.RemoveDynamic(this, &UAesirCombatResultWidget::HandleRetry); }
	if (BTN_RestartFromBeginning.IsValid())
	{
		BTN_RestartFromBeginning->OnClicked.RemoveDynamic(this, &UAesirCombatResultWidget::HandleRestartFromBeginning);
	}
	if (BTN_ReturnToMenu) { BTN_ReturnToMenu->OnClicked.RemoveDynamic(this, &UAesirCombatResultWidget::HandleReturnToMenu); }
	if (BTN_Quit) { BTN_Quit->OnClicked.RemoveDynamic(this, &UAesirCombatResultWidget::HandleQuit); }
	Super::NativeDestruct();
}

void UAesirCombatResultWidget::SetMatchResult(EAesirMatchResult Result)
{
	if (DisplayedResult != EAesirMatchResult::None) { return; }
	DisplayedResult = Result;
	RefreshResult();
}

void UAesirCombatResultWidget::RefreshResult()
{
	if (DisplayedResult == EAesirMatchResult::Victory)
	{
		ShowVictory();
		return;
	}
	if (DisplayedResult != EAesirMatchResult::Defeat || !TXT_Result || !BTN_Restart || !DefeatMenu.IsValid()) return;
	StopAllAnimations();
	if (auto* Background = GetWidgetFromName(TEXT("Border_Background")))
		Background->SetVisibility(ESlateVisibility::Collapsed);
	const auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	const bool bRetryBoss = Mode && Mode->CanRetryBoss();
	const bool bRetryBridge = Mode && Mode->CanRetryBridge();
	const bool bRetryTutorial = Mode && Mode->CanRetryTutorial();
	const bool bHasCheckpoint = bRetryBoss || bRetryTutorial || bRetryBridge;
	TXT_Result->SetText(NSLOCTEXT("AesirResult", "LostInValhalla", "迷失于英灵殿"));
	TXT_Result->SetRenderOpacity(0.f);
	if (BTN_RestartFromBeginning.IsValid())
		BTN_RestartFromBeginning->SetVisibility(bHasCheckpoint ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	SAesirCampfireMenu::StyleCentered(Cast<UVerticalBox>(BTN_Restart->GetParent()), TXT_Result, bHasCheckpoint ? 4 : 3);
	for (auto* Button : {BTN_Restart.Get(), BTN_RestartFromBeginning.Get(), BTN_ReturnToMenu.Get(), BTN_Quit.Get()})
	{
		if (!Button) continue;
		Button->SetIsEnabled(false);
		Button->SetRenderOpacity(0.f);
	}
	if (auto* Label = Cast<UTextBlock>(BTN_ReturnToMenu->GetContent()))
		Label->SetText(NSLOCTEXT("AesirResult", "BackToMain", "返回主菜单"));
	if (auto* Label = Cast<UTextBlock>(BTN_Restart->GetContent()))
	{
		Label->SetText(bRetryBoss ? NSLOCTEXT("AesirResult", "RetryBoss", "再战首领")
			: bRetryBridge ? NSLOCTEXT("AesirResult", "RetryBridge", "返回桥头")
			: bRetryTutorial ? NSLOCTEXT("AesirResult", "RetryTutorial", "重试教学")
			: NSLOCTEXT("AesirResult", "Retry", "重试"));
	}
}

void UAesirCombatResultWidget::AdvanceDefeat(float DeltaSeconds)
{
	if (bDefeatReady || !TXT_Result || !BTN_Restart) return;
	const auto Menu = DefeatMenu.Pin();
	if (!Menu) return;
	DefeatElapsed += DeltaSeconds;
	if (BlackoutAt < 0.f)
	{
		// A camera fade affects the world, not Slate. Cover the HUD as well once the
		// camera reaches black. Maps without this shot get a bounded fallback fade.
		auto* PC = GetOwningPlayer();
		auto* Camera = PC ? PC->PlayerCameraManager.Get() : nullptr;
		const bool bCameraBlack = Camera && Camera->bEnableFading && Camera->FadeAmount >= .999f;
		const float Cover = bCameraBlack ? 1.f : FMath::SmoothStep(2.5f, 2.875f, DefeatElapsed);
		Menu->SetBlackout(Cover);
		if (Cover >= 1.f)
		{
			BlackoutAt = DefeatElapsed;
			UE_LOG(LogAesirWarden, Display, TEXT("Defeat blackout: seconds=%.2f camera=%d"), BlackoutAt, bCameraBlack);
		}
		return; // Present at least one fully black frame before revealing anything.
	}
	const float Elapsed = DefeatElapsed - BlackoutAt;
	TXT_Result->SetRenderOpacity(FMath::SmoothStep(.12f, .76f, Elapsed));
	const float Alpha = FMath::SmoothStep(.42f, .96f, Elapsed);
	for (auto* Button : {BTN_Restart.Get(), BTN_RestartFromBeginning.Get(), BTN_ReturnToMenu.Get(), BTN_Quit.Get()})
	{
		if (!Button) continue;
		Button->SetRenderOpacity(Alpha);
		if (Alpha >= 1.f && Button->IsVisible()) Button->SetIsEnabled(true);
	}
	if (Alpha >= 1.f)
	{
		bDefeatReady = true;
		if (auto* PC = GetOwningPlayer()) PC->SetShowMouseCursor(true);
		FocusDefaultAction();
	}
}

void UAesirCombatResultWidget::ShowVictory()
{
	// SetMatchResult may run before RebuildWidget, or after a Blueprint already added the page.
	if (!VictoryLogo.IsValid() || !BTN_ReturnToMenu || !BTN_Quit || VictoryLogo->GetContent()) return;
	// Only the logo and the actions fade. Keep the full-screen backdrop opaque from frame one.
	StopAllAnimations();
	SetRenderOpacity(1.f);
	auto* Actions = CastChecked<UVerticalBox>(VictoryLogo->GetParent());
	Actions->SetRenderOpacity(1.f);
	if (auto* Panel = Cast<UCanvasPanelSlot>(Actions->Slot))
	{
		Panel->SetAutoSize(true);
		Panel->SetAnchors(FAnchors(.5f));
		Panel->SetAlignment(FVector2D(.5f));
		Panel->SetPosition(FVector2D::ZeroVector);
		Panel->SetZOrder(1);
	}
	auto* Background = Cast<UBorder>(GetWidgetFromName(TEXT("Border_Background")));
	if (!Background)
	{
		if (auto* Canvas = Cast<UCanvasPanel>(Actions->GetParent()))
		{
			Background = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("Border_Background"));
			Canvas->AddChildToCanvas(Background);
		}
	}
	if (Background)
	{
		Background->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		Background->SetRenderOpacity(1.f);
		Background->SetBrush(FSlateColorBrush(FLinearColor::Black));
		Background->SetBrushColor(FLinearColor::Black);
		if (auto* Panel = Cast<UCanvasPanelSlot>(Background->Slot))
		{
			Panel->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
			Panel->SetOffsets(FMargin(0.f));
			Panel->SetZOrder(0);
		}
	}
	if (TXT_Result) TXT_Result->SetVisibility(ESlateVisibility::Collapsed);
	for (auto* Retry : {BTN_Restart.Get(), BTN_RestartFromBeginning.Get()})
	{
		if (!Retry) continue;
		Retry->SetIsEnabled(false);
		Retry->SetVisibility(ESlateVisibility::Collapsed);
	}

	auto* MenuFont = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
	auto* Logo = LoadObject<UTexture2D>(nullptr, TEXT("/Game/Aesir/UI/Art/Logo/logo.logo"), nullptr, LOAD_NoWarn);
	if (Logo)
	{
		auto* Image = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass(), TEXT("Img_VictoryLogo"));
		Image->SetBrushFromTexture(Logo);
		VictoryLogo->SetContent(Image);
	}
	else
	{
		auto* Title = WidgetTree->ConstructWidget<UTextBlock>();
		Title->SetText(NSLOCTEXT("AesirMainMenu", "GameTitle", "AESIR\nWARDEN"));
		auto TitleFont = Title->GetFont();
		if (MenuFont) TitleFont.FontObject = MenuFont;
		TitleFont.Size = 72;
		Title->SetFont(TitleFont);
		Title->SetJustification(ETextJustify::Center);
		Title->SetColorAndOpacity(FSlateColor(FLinearColor(1.f, .74f, .33f)));
		VictoryLogo->SetContent(Title);
	}
	VictoryLogo->SetVisibility(ESlateVisibility::HitTestInvisible);
	VictoryLogo->SetRenderOpacity(0.f);

	for (UButton* Button : {BTN_ReturnToMenu.Get(), BTN_Quit.Get()})
	{
		Button->SetIsEnabled(false);
		Button->SetRenderOpacity(0.f);
		Button->SetBackgroundColor(FLinearColor::White);
		Button->SetColorAndOpacity(FLinearColor::White);
		if (auto* Row = Cast<UVerticalBoxSlot>(Button->Slot))
			Row->SetPadding(FMargin(72.f, 6.f));
		if (auto* Label = Cast<UTextBlock>(Button->GetContent()))
		{
			auto Face = Label->GetFont();
			if (MenuFont) Face.FontObject = MenuFont;
			Face.Size = 27;
			Face.LetterSpacing = 115;
			Label->SetFont(Face);
			Label->SetJustification(ETextJustify::Center);
		}
		for (EUINavigation Direction : {EUINavigation::Up, EUINavigation::Down})
			Button->SetNavigationRuleExplicit(Direction, Button == BTN_Quit.Get() ? BTN_ReturnToMenu.Get() : BTN_Quit.Get());
	}
	StyleActions(nullptr);
}

void UAesirCombatResultWidget::AdvanceVictory(float DeltaSeconds)
{
	if (VictoryElapsed >= 1.3f || !VictoryLogo.IsValid() || !BTN_ReturnToMenu || !BTN_Quit) return;
	VictoryElapsed += DeltaSeconds;
	VictoryLogo->SetRenderOpacity(FMath::SmoothStep(.08f, 1.08f, VictoryElapsed));
	const float ActionAlpha = FMath::SmoothStep(.60f, 1.30f, VictoryElapsed);
	BTN_ReturnToMenu->SetRenderOpacity(ActionAlpha);
	BTN_Quit->SetRenderOpacity(ActionAlpha);
	// Ignore a held execution input until the player can see the choice.
	if (ActionAlpha >= .5f && !BTN_ReturnToMenu->GetIsEnabled())
	{
		BTN_ReturnToMenu->SetIsEnabled(true);
		BTN_Quit->SetIsEnabled(true);
		FocusDefaultAction();
	}
}

void UAesirCombatResultWidget::FocusDefaultAction()
{
	UButton* Action = DisplayedResult == EAesirMatchResult::Victory ? BTN_ReturnToMenu.Get() : BTN_Restart.Get();
	if (Action && Action->GetIsEnabled())
	{
		Action->SetUserFocus(GetOwningPlayer());
		if (DisplayedResult == EAesirMatchResult::Victory) StyleActions(Action);
	}
	else { SetUserFocus(GetOwningPlayer()); }
}

void UAesirCombatResultWidget::HandleRetry()
{
	if (DisplayedResult == EAesirMatchResult::Defeat && bDefeatReady)
	{
		UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIConfirm);
		OnRetryRequested.Broadcast();
	}
}

void UAesirCombatResultWidget::HandleRestartFromBeginning()
{
	UWorld* World = GetWorld();
	if (!World || DisplayedResult != EAesirMatchResult::Defeat || !bDefeatReady) { return; }
	if (auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		Mode && (Mode->CanRetryBoss() || Mode->CanRetryTutorial() || Mode->CanRetryBridge()))
	{
		UAesirEncounterAudioSubsystem::PlayUI(World, EAesirAudioCue::UIConfirm);
		Mode->RequestRestartFromBeginning();
	}
}

void UAesirCombatResultWidget::HandleReturnToMenu()
{
	if (DisplayedResult != EAesirMatchResult::None && BTN_ReturnToMenu && BTN_ReturnToMenu->GetIsEnabled())
	{
		UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIBack);
		OnReturnToMenuRequested.Broadcast();
	}
}

void UAesirCombatResultWidget::HandleQuit()
{
	if (DisplayedResult != EAesirMatchResult::None && BTN_Quit && BTN_Quit->GetIsEnabled())
	{
		UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIConfirm);
		OnQuitRequested.Broadcast();
	}
}
