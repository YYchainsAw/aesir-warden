// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/AesirPauseMenuWidget.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Blueprint/WidgetTree.h"
#include "UI/SAesirCampfireMenu.h"
#include "Widgets/Layout/SBackgroundBlur.h"
#include "Widgets/SOverlay.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "UI/AesirSettingsMenuWidget.h"

#define LOCTEXT_NAMESPACE "AesirPause"

TSharedRef<SWidget> UAesirPauseMenuWidget::RebuildWidget()
{
	if (!WidgetTree) return Super::RebuildWidget();
	SetIsFocusable(true);
	if (!WidgetTree->RootWidget)
	{
		auto* Root = WidgetTree->ConstructWidget<UCanvasPanel>();
		WidgetTree->RootWidget = Root;
		auto* List = WidgetTree->ConstructWidget<UVerticalBox>();
		Root->AddChildToCanvas(List);
		auto* Title = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), TEXT("Txt_PauseTitle"));
		Title->SetText(LOCTEXT("Title", "游戏暂停"));
		List->AddChildToVerticalBox(Title);

		auto AddAction = [&](FName Name, const FText& Text)
		{
			auto* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
			auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
			Label->SetText(Text);
			Button->SetContent(Label);
			List->AddChildToVerticalBox(Button);
			Actions.Add(Button);
			return Button;
		};
		AddAction(TEXT("Btn_Resume"), LOCTEXT("Resume", "继续游戏"))->OnClicked.AddDynamic(this, &ThisClass::Resume);
		AddAction(TEXT("Btn_Settings"), LOCTEXT("Settings", "设置"))->OnClicked.AddDynamic(this, &ThisClass::Settings);
		AddAction(TEXT("Btn_ReturnToMenu"), LOCTEXT("Menu", "返回主菜单"))->OnClicked.AddDynamic(this, &ThisClass::ReturnToMenu);
		AddAction(TEXT("Btn_Quit"), LOCTEXT("Quit", "退出游戏"))->OnClicked.AddDynamic(this, &ThisClass::Quit);
		for (int32 I = 0; I < Actions.Num(); ++I)
		{
			Actions[I]->SetNavigationRuleExplicit(EUINavigation::Up, Actions[(I + Actions.Num() - 1) % Actions.Num()]);
			Actions[I]->SetNavigationRuleExplicit(EUINavigation::Down, Actions[(I + 1) % Actions.Num()]);
		}
		SAesirCampfireMenu::StyleCentered(List, Title, Actions.Num());
	}

	auto Contents = Super::RebuildWidget();
	return SNew(SOverlay)
		+ SOverlay::Slot()[SNew(SBackgroundBlur).BlurStrength(6.f).Visibility(EVisibility::HitTestInvisible)]
		+ SOverlay::Slot()[SNew(SAesirCampfireMenu, WidgetTree.Get(), SAesirCampfireMenu::ELayout::Pause)[Contents]];
}

void UAesirPauseMenuWidget::FocusResume()
{
	if (!Actions.IsEmpty()) Actions[0]->SetUserFocus(GetOwningPlayer());
}

FReply UAesirPauseMenuWidget::NativeOnPreviewKeyDown(const FGeometry& Geometry, const FKeyEvent& Key)
{
	if (Key.GetKey() == EKeys::Escape || Key.GetKey() == EKeys::Gamepad_Special_Right ||
		Key.GetKey() == EKeys::Gamepad_FaceButton_Right)
	{
		if (!Key.IsRepeat()) Resume();
		return FReply::Handled();
	}
	return Super::NativeOnPreviewKeyDown(Geometry, Key);
}

FReply UAesirPauseMenuWidget::NativeOnMouseButtonDown(const FGeometry&, const FPointerEvent&)
{
	FocusResume();
	return FReply::Handled();
}

void UAesirPauseMenuWidget::Resume()
{
	if (SettingsPage) return;
	UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIBack);
	if (auto* PC = Cast<AAesirCombatPrototypePlayerController>(GetOwningPlayer())) PC->ResumeGameplay();
}

void UAesirPauseMenuWidget::Settings()
{
	if (SettingsPage || !GetOwningPlayer()) return;
	UClass* PageClass = LoadClass<UAesirSettingsMenuWidget>(nullptr,
		TEXT("/Game/Aesir/UI/Menus/WBP_SettingsMenu.WBP_SettingsMenu_C"), nullptr, LOAD_NoWarn);
	SettingsPage = CreateWidget<UAesirSettingsMenuWidget>(GetOwningPlayer(),
		PageClass ? PageClass : UAesirSettingsMenuWidget::StaticClass());
	if (!SettingsPage) return;
	UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIConfirm);
	SettingsPage->OnClosed.AddUniqueDynamic(this, &ThisClass::CloseSettings);
	SetVisibility(ESlateVisibility::Hidden);
	SettingsPage->AddToViewport(310);
}

void UAesirPauseMenuWidget::CloseSettings()
{
	SettingsPage->OnClosed.RemoveDynamic(this, &ThisClass::CloseSettings);
	SettingsPage = nullptr;
	SetVisibility(ESlateVisibility::Visible);
	Actions[1]->SetUserFocus(GetOwningPlayer());
}

void UAesirPauseMenuWidget::NativeDestruct()
{
	if (SettingsPage)
	{
		SettingsPage->OnClosed.RemoveDynamic(this, &ThisClass::CloseSettings);
		SettingsPage->RemoveFromParent();
		SettingsPage = nullptr;
	}
	Super::NativeDestruct();
}

void UAesirPauseMenuWidget::ReturnToMenu()
{
	UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIConfirm);
	if (auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>()) Mode->RequestReturnToMenu();
}

void UAesirPauseMenuWidget::Quit()
{
	UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIConfirm);
	if (auto* Mode = GetWorld()->GetAuthGameMode<AAesirCombatPrototypeGameMode>()) Mode->RequestQuitMatch();
}

#undef LOCTEXT_NAMESPACE
