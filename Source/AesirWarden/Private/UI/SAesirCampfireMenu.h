#pragma once

#include "Blueprint/WidgetTree.h"
#include "Audio/AesirEncounterAudioSubsystem.h"
#include "Components/Button.h"
#include "Components/TextBlock.h"
#include "Layout/ArrangedWidget.h"
#include "Rendering/DrawElements.h"
#include "Widgets/SCompoundWidget.h"

/** Paint the campfire scrim behind the authored UMG controls without intercepting clicks. */
class SAesirCampfireMenu final : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAesirCampfireMenu) {}
		SLATE_DEFAULT_SLOT(FArguments, Content)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args, UWidgetTree* Tree)
	{
		ChildSlot[Args._Content.Widget];
		SetVisibility(EVisibility::SelfHitTestInvisible);
		for (const TCHAR* Name : {TEXT("Btn_Start"), TEXT("Btn_Settings"), TEXT("Btn_Credits"), TEXT("Btn_Quit"), TEXT("Btn_Back")})
		{
			if (auto* Button = Cast<UButton>(Tree->FindWidget(FName(Name))))
				Rows.Add({Button, Cast<UTextBlock>(Button->GetContent())});
		}
		Details = Tree->FindWidget(TEXT("MenuDetails"));
		Preset = Cast<UButton>(Tree->FindWidget(TEXT("Btn_BossPreset")));
		Hint = Cast<UTextBlock>(Tree->FindWidget(TEXT("Txt_PresetHint")));
	}

	virtual void Tick(const FGeometry& Geometry, const double Now, const float Delta) override
	{
		SCompoundWidget::Tick(Geometry, Now, Delta);
		const bool bDetails = Details.IsValid() && Details->IsVisible();
		UButton* Hovered = nullptr;
		UButton* Focused = nullptr;
		for (FRow& Row : Rows)
		{
			UButton* Button = Row.Button.Get();
			if (!Button || !Button->GetIsEnabled() || bDetails != (Button->GetFName() == TEXT("Btn_Back"))) continue;
			if (Button->IsHovered()) Hovered = Button;
			if (Button->HasAnyUserFocus()) Focused = Button;
		}
		// A stationary cursor must not steal the selection after keyboard navigation.
		if (Hovered && Hovered != LastHover.Get() && (Focused || (Preset.IsValid() && Preset->HasAnyUserFocus())) && !Hovered->HasAnyUserFocus())
		{
			Hovered->SetKeyboardFocus();
			Focused = Hovered;
		}
		LastHover = Hovered;
		UButton* Selected = Focused ? Focused : Hovered;
		if (Selected && Selected != LastSelection.Get())
		{
			if (LastSelection.IsValid() && !bDetails && LastSelection->GetFName() != TEXT("Btn_Back"))
				UAesirEncounterAudioSubsystem::PlayUI(Selected->GetWorld(), EAesirAudioCue::UIFocus);
			LastSelection = Selected;
		}
		for (FRow& Row : Rows)
		{
			const bool bSelected = Selected && Row.Button.Get() == Selected;
			const float NewWeight = FMath::FInterpConstantTo(Row.Weight, bSelected ? 1.f : 0.f, Delta, 6.25f);
			if (Row.Weight == NewWeight) continue;
			Row.Weight = NewWeight;
			if (auto* Label = Row.Label.Get())
			{
				// Rasterize the selected text at its final size to keep fine strokes sharp.
				auto Font = Label->GetFont();
				const int32 Size = 27 + FMath::RoundToInt(3.f * Row.Weight);
				if (Font.Size != Size)
				{
					Font.Size = Size;
					Label->SetFont(Font);
				}
				Label->SetColorAndOpacity(FSlateColor(FMath::Lerp(
					FLinearColor(.79f,.78f,.71f), FLinearColor(1.f,.74f,.33f), Row.Weight)));
			}
			Invalidate(EInvalidateWidgetReason::Paint);
		}

		auto* Button = Preset.Get();
		auto* Label = Button ? Cast<UTextBlock>(Button->GetContent()) : nullptr;
		if (Label && Hint.IsValid())
		{
			if (!LastLevel.EqualTo(Label->GetText()))
			{
				if (!LastLevel.IsEmpty()) HintUntil = Now + 2.7;
				LastLevel = Label->GetText();
			}
			const bool bShow = !bDetails && Button->IsVisible() &&
				(Button->IsHovered() || Button->HasAnyUserFocus() || Now < HintUntil);
			if (bShow != Hint->IsVisible())
				Hint->SetVisibility(bShow ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
		}
	}

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& Clip,
		FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bEnabled) const override
	{
		const FVector2f Size(G.GetLocalSize());
		const float Opacity = Style.GetColorAndOpacityTint().A;
		const float S = FMath::Min(Size.X / 1920.f, Size.Y / 1080.f);
		const float X = Size.X * .5f + 480.f * S;
		auto Shade = [Opacity](float A) { return FLinearColor(.002f, .008f, .015f, A * Opacity); };
		FSlateDrawElement::MakeGradient(Out, Layer, G.ToPaintGeometry(),
			{{FVector2f(0,0), Shade(0)}, {FVector2f(X - 680*S,0), Shade(0)}, {FVector2f(X - 300*S,0), Shade(.38f)},
			 {FVector2f(X,0), Shade(.59f)}, {FVector2f(Size.X,0), Shade(.64f)}}, Orient_Vertical);
		FSlateDrawElement::MakeGradient(Out, Layer+1, G.ToPaintGeometry(),
			{{FVector2f(0,0), Shade(0)}, {FVector2f(0,Size.Y*.76f), Shade(0)}, {FVector2f(0,Size.Y), Shade(.60f)}}, Orient_Horizontal);

		auto Line = [&](TArray<FVector2f> Points, float Alpha, float Width = 1.4f)
		{
			FSlateDrawElement::MakeLines(Out, Layer+2, G.ToPaintGeometry(), MoveTemp(Points),
				ESlateDrawEffect::None, FLinearColor(.92f,.66f,.31f,Alpha*Opacity), true, S*Width);
		};
		// Only a faint engraved arc is visible through the mist behind the title.
		const FVector2f Hub(X, Size.Y*.5f - 220.f*S);
		for (float Radius : {430.f, 436.f, 485.f})
		{
			TArray<FVector2f> Arc;
			Arc.Reserve(129);
			for (int32 I = 0; I <= 128; ++I)
			{
				const float Angle = I * (2.f * UE_PI / 128.f);
				Arc.Add(Hub + FVector2f(FMath::Cos(Angle), FMath::Sin(Angle)) * (Radius*S));
			}
			Line(MoveTemp(Arc), .075f, 1.f);
		}
		for (int32 I=0; I<60; ++I)
		{
			const float Angle = I * (2.f * UE_PI / 60.f);
			const FVector2f D = FVector2f(FMath::Cos(Angle), FMath::Sin(Angle)) * S;
			const FVector2f N(-D.Y,D.X);
			const FVector2f Center = Hub + D*460;
			Line({Hub + D*437, Hub + D*(I%3 ? 447.f : 482.f)}, .10f, 1.f);
			if (!(I%3)) Line({Center-D*12,Center-N*10,Center+D*12,Center+N*10,Center-D*12},.10f);
		}
		// A button that doesn't tick can have empty cached geometry. Use this
		// frame's arrangement so the highlight also follows DPI and page changes.
		TSet<TSharedRef<SWidget>> Targets;
		for (const FRow& Row : Rows)
		{
			if (!Row.Button.IsValid() || Row.Weight <= 0.f) continue;
			if (auto Widget = Row.Button->GetCachedWidget()) Targets.Add(Widget.ToSharedRef());
		}
		TMap<TSharedRef<SWidget>, FArrangedWidget> Arranged;
		if (!Targets.IsEmpty()) FindChildGeometries(G, Targets, Arranged);
		for (const FRow& Row : Rows)
		{
			if (!Row.Button.IsValid() || Row.Weight <= 0.f) continue;
			auto Widget = Row.Button->GetCachedWidget();
			const FArrangedWidget* Match = Widget ? Arranged.Find(Widget.ToSharedRef()) : nullptr;
			if (!Match) continue;
			const FGeometry& B = Match->Geometry;
			const FVector2f C(G.AbsoluteToLocal(B.LocalToAbsolute(B.GetLocalSize() * .5)));
			const float W = (215.f + 45.f*Row.Weight)*S;
			auto Band = [&](float Y, float Height, float Alpha)
			{
				const FLinearColor Ink(.94f,.62f,.22f,Opacity*Alpha*Row.Weight);
				FSlateDrawElement::MakeGradient(Out, Layer+3,
					G.ToPaintGeometry(FVector2f(2*W,Height), FSlateLayoutTransform(C+FVector2f(-W,Y))),
					{{FVector2f(0,0), FLinearColor::Transparent},{FVector2f(W,0), Ink},{FVector2f(2*W,0), FLinearColor::Transparent}}, Orient_Vertical);
			};
			Band(-37*S,74*S,.18f);
			Band(-37*S,1.4f*S,.85f);
			Band(37*S,1.4f*S,.85f);
			for (float Side : {-1.f,1.f})
			{
				const FVector2f P = C + FVector2f(Side*W*.59f,0);
				const FVector2f D(Side*S,0), N(0,10*S);
				Line({P-D*8,P-N,P+D*8,P+N,P-D*8},.95f*Row.Weight,1.7f);
				Line({P+D*13,P+D*55},.85f*Row.Weight);
				Line({P+D*33-N*.6f,P+D*26,P+D*33+N*.6f},.85f*Row.Weight);
			}
		}
		return SCompoundWidget::OnPaint(Args, G, Clip, Out, Layer+4, Style, bEnabled);
	}

private:
	struct FRow
	{
		TWeakObjectPtr<UButton> Button;
		TWeakObjectPtr<UTextBlock> Label;
		float Weight = 0.f;
	};
	TArray<FRow> Rows;
	TWeakObjectPtr<UButton> Preset, LastHover, LastSelection;
	TWeakObjectPtr<UWidget> Details;
	TWeakObjectPtr<UTextBlock> Hint;
	FText LastLevel;
	double HintUntil = 0.;
};
