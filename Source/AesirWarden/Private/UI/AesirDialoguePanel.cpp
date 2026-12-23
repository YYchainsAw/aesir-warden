// Copyright (c) 2026 YYchainsAw. All rights reserved.
#include "UI/AesirDialoguePanel.h"
#include "UI/SAesirDialogueFrame.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/Font.h"
#include "Widgets/Layout/SScaleBox.h"

TSharedRef<SWidget> UAesirDialoguePanel::RebuildWidget()
{
	TSharedPtr<SBox> Area;
	TSharedRef<SWidget> Result = SNew(SScaleBox).Visibility(EVisibility::SelfHitTestInvisible).Stretch(EStretch::ScaleToFit)
		.HAlign(HAlign_Right).VAlign(VAlign_Bottom)
		[
			SAssignNew(Area,SBox).Visibility(EVisibility::SelfHitTestInvisible).WidthOverride(1920).HeightOverride(1080)
			.HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0,0,64,56))
			[
				SNew(SAesirDialogueFrame).Caption(bCaption)[Super::RebuildWidget()]
			]
		];
	Dock = Area;
	return Result;
}

void UAesirDialoguePanel::SetClearance(float Height)
{
	if (auto Area = Dock.Pin()) Area->SetPadding(FMargin(0,0,64,56+Height));
}

UAesirDialoguePanel* UAesirDialoguePanel::AddCaption(UWidgetTree& Tree, UCanvasPanel& Canvas, FName LineName)
{
	auto* Panel = Tree.ConstructWidget<UAesirDialoguePanel>(StaticClass(), TEXT("AliceDialogue"));
	Panel->bCaption = true;
	auto* Slot = Canvas.AddChildToCanvas(Panel);
	Slot->SetAnchors(FAnchors(0,0,1,1));
	Slot->SetOffsets(FMargin(0));
	Slot->SetZOrder(20);
	Panel->SetVisibility(ESlateVisibility::Collapsed);
	auto* Font = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
	if (!Font) Font = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto"));
	auto Add = [&](FName Name, int32 Size, FLinearColor Tint)
	{
		auto* Label = Tree.ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
		FSlateFontInfo Face(Font, Size, TEXT("Regular"));
		Face.LetterSpacing = Size > 20 ? 72 : 18;
		Face.OutlineSettings.OutlineSize = 1;
		Face.OutlineSettings.OutlineColor = FLinearColor(.003f,.006f,.01f,.55f);
		Label->SetFont(Face);
		Label->SetColorAndOpacity(FSlateColor(Tint));
		Label->SetShadowOffset(FVector2D(1,2));
		Label->SetShadowColorAndOpacity(FLinearColor::Black);
		Label->SetWrapTextAt(400.f);
		Label->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
		Panel->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,1));
		return Label;
	};
	Add(TEXT("AliceSpeaker"),21,FLinearColor(1.f,.74f,.33f))->SetText(NSLOCTEXT("CompanionChat","Alice","艾莉"));
	Add(LineName,20,FLinearColor(.91f,.88f,.78f));
	return Panel;
}
