// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/AesirPauseMenuWidget.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateColorBrush.h"
#include "Components/BackgroundBlur.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/Font.h"
#include "Framework/AesirCombatPrototypeGameMode.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "UI/AesirSettingsMenuWidget.h"

#define LOCTEXT_NAMESPACE "AesirPause"

TSharedRef<SWidget> UAesirPauseMenuWidget::RebuildWidget()
{
	if (!WidgetTree || WidgetTree->RootWidget) return Super::RebuildWidget();
	SetIsFocusable(true);
	auto* Root = WidgetTree->ConstructWidget<UCanvasPanel>();
	WidgetTree->RootWidget = Root;
	auto* Blur = WidgetTree->ConstructWidget<UBackgroundBlur>();
	Blur->SetBlurStrength(5.f);
	auto* Shade = WidgetTree->ConstructWidget<UImage>();
	Shade->SetColorAndOpacity(FLinearColor(.005f, .012f, .019f, .72f));
	for (UWidget* Layer : {static_cast<UWidget*>(Blur), static_cast<UWidget*>(Shade)})
	{
		auto* LayerSlot = Root->AddChildToCanvas(Layer);
		LayerSlot->SetAnchors(FAnchors(0, 0, 1, 1));
		LayerSlot->SetOffsets(FMargin(0.f));
	}
	auto* List = WidgetTree->ConstructWidget<UVerticalBox>();
	auto* Center = Root->AddChildToCanvas(List);
	Center->SetAnchors(FAnchors(.5f));
	Center->SetAlignment(FVector2D(.5f, .5f));
	Center->SetAutoSize(true);
	Center->SetPosition(FVector2D::ZeroVector);

	UFont* Font = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
	auto MakeText = [&](const FText& Text, int32 Size)
	{
		auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
		Label->SetText(Text);
		auto Info = Label->GetFont();
		if (Font) Info.FontObject = Font;
		Info.Size = Size;
		Info.LetterSpacing = 90;
		Label->SetFont(Info);
		Label->SetJustification(ETextJustify::Center);
		Label->SetVisibility(ESlateVisibility::HitTestInvisible);
		Label->SetColorAndOpacity(FLinearColor(.89f, .83f, .69f));
		Label->SetShadowOffset(FVector2D(0, 2));
		Label->SetShadowColorAndOpacity(FLinearColor(0, 0, 0, .6f));
		return Label;
	};
	List->AddChildToVerticalBox(MakeText(LOCTEXT("Title", "游戏暂停"), 40));
	auto* Rule = WidgetTree->ConstructWidget<UImage>();
	Rule->SetBrush(FSlateColorBrush(FLinearColor(.82f, .57f, .25f, .7f)));
	Rule->SetDesiredSizeOverride(FVector2D(300, 1));
	List->AddChildToVerticalBox(Rule)->SetPadding(FMargin(40, 22, 40, 32));

	auto AddAction = [&](FName Name, const FText& Text)
	{
		auto* Box = WidgetTree->ConstructWidget<USizeBox>();
		Box->SetWidthOverride(380);
		Box->SetHeightOverride(64);
		List->AddChildToVerticalBox(Box)->SetPadding(FMargin(0, 4));
		auto* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
		const FSlateColorBrush Fill(FLinearColor::White);
		FButtonStyle Style;
		Style.SetNormal(Fill).SetHovered(Fill).SetPressed(Fill);
		Button->SetStyle(Style);
		Button->SetBackgroundColor(FLinearColor::Transparent);
		Button->AddChild(MakeText(Text, 25));
		Box->AddChild(Button);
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
	return Super::RebuildWidget();
}

void UAesirPauseMenuWidget::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
	Super::NativeTick(Geometry, DeltaSeconds);
	UButton* Active = nullptr;
	UButton* Hovered = nullptr;
	for (UButton* Button : Actions)
	{
		if (Button->IsHovered()) Hovered = Button;
		if (Button->HasUserFocus(GetOwningPlayer())) Active = Button;
	}
	// Only a new hover may take focus away from keyboard or gamepad navigation.
	if (Hovered && Hovered != LastHover.Get() && Hovered != Active)
	{
		Hovered->SetUserFocus(GetOwningPlayer());
		Active = Hovered;
	}
	LastHover = Hovered;
	if (!Active || Active == Selected.Get()) return;
	if (Selected.IsValid()) UAesirEncounterAudioSubsystem::PlayUI(GetWorld(), EAesirAudioCue::UIFocus);
	Selected = Active;
	for (UButton* Button : Actions)
	{
		const bool bActive = Button == Active;
		Button->SetBackgroundColor(bActive ? FLinearColor(.55f, .34f, .12f, .28f) : FLinearColor::Transparent);
		CastChecked<UTextBlock>(Button->GetContent())->SetColorAndOpacity(
			bActive ? FLinearColor(1.f, .76f, .36f) : FLinearColor(.85f, .81f, .73f));
	}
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
