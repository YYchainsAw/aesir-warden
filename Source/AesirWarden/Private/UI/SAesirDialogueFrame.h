// Copyright (c) 2026 YYchainsAw. All rights reserved.
#pragma once

#include "Rendering/DrawElements.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Layout/SBox.h"

/** Local coordinates are in the same 1920 x 1080 design space as the menu. */
class SAesirDialogueFrame final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAesirDialogueFrame) : _Caption(false) {}
		SLATE_ARGUMENT(bool, Caption)
		SLATE_DEFAULT_SLOT(FArguments, Content)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args)
	{
		bCaption = Args._Caption;
		SetVisibility(EVisibility::SelfHitTestInvisible);
		ChildSlot
		[
			// A short callout hugs its text. Chat keeps a stable input width as replies arrive.
			SNew(SBox).MinDesiredWidth(bCaption ? 300.f : 680.f).MaxDesiredWidth(bCaption ? 545.f : 680.f)
			.MinDesiredHeight(bCaption ? 100.f : 114.f)
			.Padding(bCaption ? FMargin(42,10,99,10) : FMargin(44,12,112,12)).VAlign(VAlign_Center)
			[Args._Content.Widget]
		];
	}

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& Clip,
		FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bEnabled) const override
	{
		const FVector2f Size(G.GetLocalSize());
		const float H = Size.Y;
		const float W = Size.X;
		const float Opacity = Style.GetColorAndOpacityTint().A;
		const auto Shade = [Opacity](float A) { return FLinearColor(.003f,.010f,.018f,A*Opacity); };
		const float Alpha = bCaption ? .49f : .63f;
		FSlateDrawElement::MakeGradient(Out, Layer, G.ToPaintGeometry(),
			{{FVector2f(0,0),Shade(0.f)}, {FVector2f(61,0),Shade(Alpha)},
			 {FVector2f(W-93,0),Shade(Alpha)}, {FVector2f(W,0),Shade(.08f)}}, Orient_Vertical);

		// Leave the portrait empty. A single low-contrast rim reserves its position.
		const FVector2f Center(W - (bCaption ? 51.f : 59.f), H*.5f);
		const float Radius = bCaption ? 31.f : 38.f;
		TArray<FVector2f> Ring;
		Ring.Reserve(49);
		for (int32 I = 0; I <= 48; ++I)
		{
			const float T = I * (2.f * UE_PI / 48.f);
			Ring.Add(Center + FVector2f(FMath::Cos(T),FMath::Sin(T)) * Radius);
		}
		FSlateDrawElement::MakeLines(Out, Layer+1, G.ToPaintGeometry(), MoveTemp(Ring),
			ESlateDrawEffect::None, FLinearColor(.96f,.69f,.32f,.34f*Opacity), true, 1.1f);
		return SCompoundWidget::OnPaint(Args,G,Clip,Out,Layer+2,Style,bEnabled);
	}
private:
	bool bCaption = false;
};
