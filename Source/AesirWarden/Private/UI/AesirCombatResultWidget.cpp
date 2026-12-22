// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/AesirCombatResultWidget.h"

#include "AI/Companion/AesirCompanionAIController.h"
#include "AesirWarden.h"
#include "Characters/Companion/AesirCompanionCharacter.h"
#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/World.h"
#include "EngineUtils.h"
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
	if (!IsDesignTime() && WidgetTree && BTN_Restart && !WidgetTree->FindWidget(TEXT("TXT_AliceVictory")))
	{
		if (auto* Actions = Cast<UVerticalBox>(BTN_Restart->GetParent()))
		{
			auto* Caption = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("TXT_AliceVictory"));
			FSlateFontInfo Font = Caption->GetFont();
			Font.Size = 18;
			Caption->SetFont(Font);
			Caption->SetColorAndOpacity(FSlateColor(FLinearColor(0.98f, 0.85f, 0.62f)));
			Caption->SetShadowOffset(FVector2D(0, 2));
			Caption->SetShadowColorAndOpacity(FLinearColor::Black);
			Caption->SetJustification(ETextJustify::Center);
			Caption->SetVisibility(ESlateVisibility::Collapsed);
			Actions->AddChildToVerticalBox(Caption)->SetPadding(FMargin(0.f, 14.f, 0.f, 0.f));

			auto* Reply = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), TEXT("BTN_AliceReply"));
			auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
			Label->SetFont(Font);
			Label->SetJustification(ETextJustify::Center);
			Reply->SetContent(Label);
			Reply->SetVisibility(ESlateVisibility::Collapsed);
			Actions->AddChildToVerticalBox(Reply)->SetPadding(FMargin(12.f, 8.f));
			AliceReplyButton = Reply;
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
	if (AliceReplyButton.IsValid())
		AliceReplyButton->OnClicked.AddUniqueDynamic(this, &UAesirCombatResultWidget::HandleAliceReply);
	RefreshResult();
	StyleActions(nullptr);
}

void UAesirCombatResultWidget::StyleActions(UButton* FocusedButton)
{
	const FLinearColor Gold(0.91f, 0.65f, 0.28f);
	const FLinearColor Ink(0.008f, 0.014f, 0.021f, 0.93f);
	const FLinearColor Bronze(0.37f, 0.25f, 0.11f);
	for (UButton* Button : {BTN_Restart.Get(), BTN_RestartFromBeginning.Get(), BTN_ReturnToMenu.Get(), BTN_Quit.Get(), AliceReplyButton.Get()})
	{
		if (!Button) continue;
		const bool bFocused = Button == FocusedButton;
		FButtonStyle Style = Button->GetStyle();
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
	// Slate's button hover style alone does not identify a keyboard or gamepad selection.
	UButton* Focused = nullptr;
	for (UButton* Button : {BTN_Restart.Get(), BTN_RestartFromBeginning.Get(), BTN_ReturnToMenu.Get(), BTN_Quit.Get(), AliceReplyButton.Get()})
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
	if (AliceReplyButton.IsValid())
		AliceReplyButton->OnClicked.RemoveDynamic(this, &UAesirCombatResultWidget::HandleAliceReply);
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
		// Preserve the portrait behind the authored result page and its fade-in.
		if (auto* Background = Cast<UBorder>(GetWidgetFromName(TEXT("Border_Background"))))
			Background->SetBrushColor(FLinearColor(.008f, .018f, .039f, .48f));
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
		TXT_Result->SetText(DisplayedResult == EAesirMatchResult::Victory
			? NSLOCTEXT("AesirResult", "Victory", "VICTORY")
			: DisplayedResult == EAesirMatchResult::Defeat
				? NSLOCTEXT("AesirResult", "Defeat", "DEFEAT") : FText::GetEmpty());
		TXT_Result->SetColorAndOpacity(FSlateColor(DisplayedResult == EAesirMatchResult::Victory
			? FLinearColor(0.61f, 0.9f, 0.66f) : FLinearColor(0.96f, 0.55f, 0.49f)));
	}
	const bool bTerminal = DisplayedResult != EAesirMatchResult::None;
	const UWorld* World = GetWorld();
	const auto* Mode = bTerminal && World ? World->GetAuthGameMode<AAesirCombatPrototypeGameMode>() : nullptr;
	const bool bRetryBoss = Mode && Mode->CanRetryBoss();
	const bool bRetryBridge = Mode && Mode->CanRetryBridge();
	const bool bRetryTutorial = Mode && Mode->CanRetryTutorial();
	bool bShowAlice = false;
	VictorySpeaker.Reset();
	if (AliceReplyButton.IsValid()) AliceReplyButton->SetVisibility(ESlateVisibility::Collapsed);
	if (auto* Caption = Cast<UTextBlock>(GetWidgetFromName(TEXT("TXT_AliceVictory"))))
	{
		Caption->SetVisibility(ESlateVisibility::Collapsed);
		if (DisplayedResult == EAesirMatchResult::Victory && World)
		{
			for (TActorIterator<AAesirCompanionAIController> It(GetWorld()); It; ++It)
			{
				const auto Exchange = It->GetVictoryExchange();
				const FText& Line = bReplied ? Exchange.Response : Exchange.Opening;
				if (Line.IsEmpty()) continue;
				VictorySpeaker = *It;
				if (AliceReplyButton.IsValid())
				{
					auto* Label = CastChecked<UTextBlock>(AliceReplyButton->GetContent());
					Label->SetText(Exchange.PlayerReply);
					AliceReplyButton->SetIsEnabled(!bReplied);
					AliceReplyButton->SetVisibility(ESlateVisibility::Visible);
				}
				Caption->SetText(Line);
				Caption->SetVisibility(ESlateVisibility::HitTestInvisible);
				bShowAlice = true;
				UE_LOG(LogAesirWarden, Display, TEXT("ALICE_VICTORY_LINE: %s"), *Line.ToString());
				break;
			}
		}
	}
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
				Panel->SetSize(FVector2D(480.0, Height + (bShowAlice ? 106.0 : 0.0)));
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

void UAesirCombatResultWidget::HandleAliceReply()
{
	if (bReplied || DisplayedResult != EAesirMatchResult::Victory || !VictorySpeaker.IsValid() ||
		!AliceReplyButton.IsValid() || !AliceReplyButton->GetIsEnabled()) return;
	auto* Caption = Cast<UTextBlock>(GetWidgetFromName(TEXT("TXT_AliceVictory")));
	const auto Exchange = VictorySpeaker->GetVictoryExchange();
	if (!Caption || Exchange.Response.IsEmpty()) return;

	bReplied = true;
	Caption->SetText(Exchange.Response);
	AliceReplyButton->SetIsEnabled(false);
	FocusDefaultAction();

	auto* Alice = Cast<AAesirCompanionCharacter>(VictorySpeaker->GetPawn());
	const bool bPlayed = Alice && Alice->PlayExplorationGesture(TEXT("gesture.nod"), true);
	UE_LOG(LogAesirWarden, Display, TEXT("ALICE_VICTORY_REPLY: played=%d line=%s"), bPlayed, *Exchange.Response.ToString());
}

void UAesirCombatResultWidget::FocusDefaultAction()
{
	if (BTN_Restart && BTN_Restart->GetIsEnabled())
	{
		BTN_Restart->SetUserFocus(GetOwningPlayer());
		StyleActions(BTN_Restart.Get());
	}
	else { SetUserFocus(GetOwningPlayer()); }
}

void UAesirCombatResultWidget::HandleRetry()
{
	if (DisplayedResult != EAesirMatchResult::None) { OnRetryRequested.Broadcast(); }
}

void UAesirCombatResultWidget::HandleRestartFromBeginning()
{
	UWorld* World = GetWorld();
	if (!World || DisplayedResult == EAesirMatchResult::None) { return; }
	if (auto* Mode = World->GetAuthGameMode<AAesirCombatPrototypeGameMode>();
		Mode && (Mode->CanRetryBoss() || Mode->CanRetryTutorial() || Mode->CanRetryBridge()))
	{
		Mode->RequestRestartFromBeginning();
	}
}

void UAesirCombatResultWidget::HandleReturnToMenu()
{
	if (DisplayedResult != EAesirMatchResult::None) { OnReturnToMenuRequested.Broadcast(); }
}

void UAesirCombatResultWidget::HandleQuit()
{
	if (DisplayedResult != EAesirMatchResult::None) { OnQuitRequested.Broadcast(); }
}
