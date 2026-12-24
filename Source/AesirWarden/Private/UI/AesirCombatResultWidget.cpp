// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/AesirCombatResultWidget.h"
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
	return Super::RebuildWidget();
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
	StyleActions(nullptr);
}

void UAesirCombatResultWidget::StyleActions(UButton* FocusedButton)
{
	const FLinearColor Gold(0.91f, 0.65f, 0.28f);
	const FLinearColor Ink(0.008f, 0.014f, 0.021f, 0.93f);
	const FLinearColor Bronze(0.37f, 0.25f, 0.11f);
	for (UButton* Button : {BTN_Restart.Get(), BTN_RestartFromBeginning.Get(), BTN_ReturnToMenu.Get(), BTN_Quit.Get()})
	{
		if (!Button) continue;
		const bool bFocused = Button == FocusedButton;
		FButtonStyle Style = Button->GetStyle();
		if (DisplayedResult == EAesirMatchResult::Victory)
		{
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
			continue;
		}
		Style.Normal = FSlateRoundedBoxBrush(bFocused ? FLinearColor(0.11f, 0.061f, 0.024f, 0.98f) : Ink,
			2.0f, bFocused ? Gold : Bronze, bFocused ? 2.0f : 1.0f);
		Style.Hovered = FSlateRoundedBoxBrush(FLinearColor(0.14f, 0.08f, 0.03f), 2.0f, Gold, 2.0f);
		Style.Pressed = FSlateRoundedBoxBrush(FLinearColor(0.06f, 0.035f, 0.01f), 2.0f, Gold, 2.0f);
		Style.NormalPadding = FMargin(24.0f, 4.0f);
		Style.PressedPadding = FMargin(24.0f, 6.0f, 24.0f, 2.0f);
		Button->SetStyle(Style);
		Button->SetBackgroundColor(FLinearColor::White);
		Button->SetColorAndOpacity(FLinearColor::White);
		if (auto* Label = Cast<UTextBlock>(Button->GetContent()))
		{
			Label->SetColorAndOpacity(FSlateColor(bFocused ? FLinearColor(1.0f, 0.82f, 0.51f)
				: FLinearColor(0.94f, 0.88f, 0.75f)));
		}
	}
	LastFocusedAction = FocusedButton;
}

void UAesirCombatResultWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	if (DisplayedResult == EAesirMatchResult::Victory) AdvanceVictory(InDeltaTime);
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
	if (DisplayedResult != EAesirMatchResult::None && DisplayedResult != Result) { return; }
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
	if (TXT_Result)
	{
		if (auto* ActionSlot = Cast<UVerticalBoxSlot>(TXT_Result->Slot))
		{
			ActionSlot->SetPadding(FMargin(0.0f, 0.0f, 0.0f, 20.0f));
		}
		FSlateFontInfo TitleFont = TXT_Result->GetFont();
		TitleFont.LetterSpacing = 145;
		TXT_Result->SetFont(TitleFont);
		TXT_Result->SetShadowOffset(FVector2D(0.0, 2.0));
		TXT_Result->SetShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.86f));
		TXT_Result->SetText(DisplayedResult == EAesirMatchResult::Defeat
			? NSLOCTEXT("AesirResult", "Defeat", "DEFEAT") : FText::GetEmpty());
		TXT_Result->SetColorAndOpacity(FSlateColor(FLinearColor(0.96f, 0.55f, 0.49f)));
	}
	const bool bTerminal = DisplayedResult != EAesirMatchResult::None;
	const UWorld* World = GetWorld();
	const auto* Mode = bTerminal && World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	const bool bRetryBoss = Mode && Mode->CanRetryBoss();
	const bool bRetryBridge = Mode && Mode->CanRetryBridge();
	const bool bRetryTutorial = Mode && Mode->CanRetryTutorial();
	if (BTN_Restart)
	{
		if (auto* Actions = Cast<UVerticalBox>(BTN_Restart->GetParent()))
		{
			if (auto* Panel = Cast<UCanvasPanelSlot>(Actions->Slot))
			{
				Panel->SetAutoSize(false);
				Panel->SetAnchors(FAnchors(0.5f));
				Panel->SetAlignment(FVector2D(0.5, 0.5));
				Panel->SetPosition(FVector2D(0.0, -30.0));
				const double Height = (bRetryBoss || bRetryTutorial || bRetryBridge) ? 454.0 : 364.0;
				Panel->SetSize(FVector2D(480.0, Height));
			}
		}
		BTN_Restart->SetIsEnabled(bTerminal);
		if (auto* Label = Cast<UTextBlock>(BTN_Restart->GetContent()))
		{
			Label->SetText(bRetryBoss ? NSLOCTEXT("AesirResult", "RetryBoss", "再战首领")
				: bRetryBridge ? NSLOCTEXT("AesirResult", "RetryBridge", "返回桥头")
				: bRetryTutorial ? NSLOCTEXT("AesirResult", "RetryTutorial", "重试教学")
				: NSLOCTEXT("AesirResult", "Retry", "重试"));
		}
	}
	if (BTN_RestartFromBeginning.IsValid())
	{
		const bool bHasCheckpoint = bRetryBoss || bRetryTutorial || bRetryBridge;
		BTN_RestartFromBeginning->SetIsEnabled(bHasCheckpoint);
		BTN_RestartFromBeginning->SetVisibility(bHasCheckpoint ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
	if (BTN_ReturnToMenu) { BTN_ReturnToMenu->SetIsEnabled(bTerminal); }
	if (BTN_Quit) { BTN_Quit->SetIsEnabled(bTerminal); }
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
		StyleActions(Action);
	}
	else { SetUserFocus(GetOwningPlayer()); }
}

void UAesirCombatResultWidget::HandleRetry()
{
	if (DisplayedResult == EAesirMatchResult::Defeat)
	{
		UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIConfirm);
		OnRetryRequested.Broadcast();
	}
}

void UAesirCombatResultWidget::HandleRestartFromBeginning()
{
	UWorld* World = GetWorld();
	if (!World || DisplayedResult != EAesirMatchResult::Defeat) { return; }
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
