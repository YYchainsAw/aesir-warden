#pragma once

#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateNoResource.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/Font.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Layout/SBox.h"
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

	enum class ELayout { Main, Pause, PendingResult, Defeat, Victory };

	static constexpr float LogoHeight = 243.f;
	static constexpr float LogoGap = 84.f;
	static constexpr float ActionHeight = 86.f;

	// Use the same type, target size and selection treatment as the campfire.
	static void StyleCentered(UVerticalBox* List, UWidget* Heading, int32 ActionCount)
	{
		if (!List || !Heading) return;
		auto* TitleText = Cast<UTextBlock>(Heading);
		const float HeaderHeight = TitleText ? 168.f : LogoHeight + LogoGap;
		if (auto* Panel = Cast<UCanvasPanelSlot>(List->Slot))
		{
			Panel->SetAutoSize(false);
			Panel->SetAnchors(FAnchors(.5f));
			Panel->SetAlignment(FVector2D(.5f));
			Panel->SetPosition(FVector2D(0, TitleText ? -16.f : 0.f));
			Panel->SetSize(FVector2D(640, HeaderHeight + ActionHeight * ActionCount));
		}
		UFont* Font = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
		auto StyleLabel = [Font](UTextBlock* Text, bool bTitle)
		{
			if (!Text) return;
			auto Face = Text->GetFont();
			if (Font) Face = FSlateFontInfo(Font, bTitle ? 49 : 27, TEXT("Regular"));
			Face.LetterSpacing = bTitle ? 160 : 115;
			Text->SetFont(Face);
			Text->SetJustification(ETextJustify::Center);
			Text->SetColorAndOpacity(bTitle ? FLinearColor(.99f,.86f,.62f) : FLinearColor(.79f,.78f,.71f));
			Text->SetShadowOffset(FVector2D(0,2));
			Text->SetShadowColorAndOpacity(FLinearColor(0,0,0,.78f));
			Text->SetVisibility(ESlateVisibility::HitTestInvisible);
		};
		StyleLabel(TitleText, true);
		if (auto* Row = Cast<UVerticalBoxSlot>(Heading->Slot))
		{
			Row->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
			Row->SetHorizontalAlignment(TitleText ? HAlign_Fill : HAlign_Center);
			Row->SetPadding(TitleText ? FMargin(0, 18, 0, 68) : FMargin(0, 0, 0, LogoGap));
		}
		for (UWidget* Child : List->GetAllChildren())
		{
			auto* Button = Cast<UButton>(Child);
			if (!Button) continue;
			auto* Row = CastChecked<UVerticalBoxSlot>(Button->Slot);
			Row->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			Row->SetPadding(FMargin(90, 5));
			Row->SetHorizontalAlignment(HAlign_Fill);
			Row->SetVerticalAlignment(VAlign_Fill);
			FButtonStyle ButtonStyle;
			ButtonStyle.Normal = ButtonStyle.Pressed = ButtonStyle.Hovered = ButtonStyle.Disabled = FSlateNoResource();
			ButtonStyle.NormalPadding = FMargin(0);
			ButtonStyle.PressedPadding = FMargin(0, 3, 0, 0);
			Button->SetStyle(ButtonStyle);
			Button->SetColorAndOpacity(FLinearColor::White);
			StyleLabel(Cast<UTextBlock>(Button->GetContent()), false);
		}
	}

	void SetBlackout(float Alpha)
	{
		Blackout = Alpha;
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	void SetCenteredLayout(UWidgetTree* Tree, ELayout InLayout)
	{
		Layout = InLayout;
		// An authored results page can enter the viewport before the match verdict.
		// Keep its legacy labels and buttons out of paint, focus and hit testing.
		if (Layout == ELayout::PendingResult)
		{
			SetVisibility(EVisibility::Collapsed);
			return;
		}
		const TCHAR* Header = Layout == ELayout::Pause ? TEXT("Txt_PauseTitle") :
			Layout == ELayout::Victory ? TEXT("VictoryLogo") : TEXT("TXT_Result");
		Title = Tree->FindWidget(Header);
		Blackout = Layout == ELayout::Victory ? 1.f : 0.f;
		Rows.Reset();
		if (Title.IsValid())
			if (auto* List = Cast<UVerticalBox>(Title->GetParent()))
				for (UWidget* Child : List->GetAllChildren())
					if (auto* Button = Cast<UButton>(Child))
						Rows.Add({Button, Cast<UTextBlock>(Button->GetContent())});
		SetVisibility(EVisibility::SelfHitTestInvisible);
	}

	void Construct(const FArguments& Args, UWidgetTree* Tree, ELayout InLayout = ELayout::Main)
	{
		Layout = InLayout;
		if (Layout != ELayout::Main)
		{
			ChildSlot
			[
				SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
				[
					SNew(SBox).WidthOverride(1920.f).HeightOverride(1080.f)[Args._Content.Widget]
				]
			];
			SetCenteredLayout(Tree, InLayout);
			return;
		}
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
		const bool bCentered = Layout != ELayout::Main;
		const float PageAlpha = Style.GetColorAndOpacityTint().A;
		if (Blackout > 0.f)
			FSlateDrawElement::MakeBox(Out, Layer++, G.ToPaintGeometry(), FCoreStyle::Get().GetBrush("WhiteBrush"),
				ESlateDrawEffect::None, FLinearColor(0,0,0,Blackout * PageAlpha));
		const float Opacity = Title.IsValid() ? PageAlpha * Title->GetRenderOpacity() : PageAlpha;
		if (Opacity <= 0.f) return SCompoundWidget::OnPaint(Args,G,Clip,Out,Layer,Style,bEnabled);
		const float S = FMath::Min(Size.X / 1920.f, Size.Y / 1080.f);
		const float X = Size.X * .5f + (bCentered ? 0.f : 480.f * S);
		if (bCentered)
		{
			const FLinearColor Edge(.002f,.005f,.009f, Opacity*(Layout == ELayout::Pause ? .85f : .58f));
			const FLinearColor Center(.012f,.026f,.037f, Opacity*(Layout == ELayout::Pause ? .76f : .46f));
			FSlateDrawElement::MakeGradient(Out, Layer, G.ToPaintGeometry(),
				{{FVector2f(0,0), Edge}, {FVector2f(0,Size.Y*.46f), Center}, {FVector2f(0,Size.Y), Edge}}, Orient_Horizontal);
		}
		else
		{
			auto Shade = [Opacity](float A) { return FLinearColor(.002f, .008f, .015f, A * Opacity); };
			FSlateDrawElement::MakeGradient(Out, Layer, G.ToPaintGeometry(),
				{{FVector2f(0,0), Shade(0)}, {FVector2f(X - 680*S,0), Shade(0)}, {FVector2f(X - 300*S,0), Shade(.38f)},
				 {FVector2f(X,0), Shade(.59f)}, {FVector2f(Size.X,0), Shade(.64f)}}, Orient_Vertical);
			FSlateDrawElement::MakeGradient(Out, Layer+1, G.ToPaintGeometry(),
				{{FVector2f(0,0), Shade(0)}, {FVector2f(0,Size.Y*.76f), Shade(0)}, {FVector2f(0,Size.Y), Shade(.60f)}}, Orient_Horizontal);
		}

		auto Line = [&](TArray<FVector2f> Points, float Alpha, float Width = 1.4f)
		{
			FSlateDrawElement::MakeLines(Out, Layer+2, G.ToPaintGeometry(), MoveTemp(Points),
				ESlateDrawEffect::None, FLinearColor(.92f,.66f,.31f,Alpha*Opacity), true, S*Width);
		};
		// Only a faint engraved arc is visible through the mist behind the title.
		const FVector2f Hub(X, Size.Y*.5f - (bCentered ? 0.f : 220.f*S));
		const float RingScale = S * (bCentered ? .77f : 1.f);
		for (float Radius : {430.f, 436.f, 485.f})
		{
			TArray<FVector2f> Arc;
			Arc.Reserve(129);
			for (int32 I = 0; I <= 128; ++I)
			{
				const float Angle = I * (2.f * UE_PI / 128.f);
				Arc.Add(Hub + FVector2f(FMath::Cos(Angle), FMath::Sin(Angle)) * (Radius*RingScale));
			}
			Line(MoveTemp(Arc), .075f, 1.f);
		}
		for (int32 I=0; I<60; ++I)
		{
			const float Angle = I * (2.f * UE_PI / 60.f);
			const FVector2f D = FVector2f(FMath::Cos(Angle), FMath::Sin(Angle)) * RingScale;
			const FVector2f N(-D.Y,D.X);
			const FVector2f Center = Hub + D*460;
			Line({Hub + D*437, Hub + D*(I%3 ? 447.f : 482.f)}, .10f, 1.f);
			if (!(I%3)) Line({Center-D*12,Center-N*10,Center+D*12,Center+N*10,Center-D*12},.10f);
		}
		if (bCentered)
		{
			// Only reveal the ornament once the title starts fading in.
			const FLinearColor Gold(.93f, .65f, .28f, Opacity);
			const FVector2f V(0,S);
			const FVector2f U(S,0);
			auto Diamond = [&](FVector2f P, float W, float H, float A)
			{
				Line({P-U*W, P-V*H, P+U*W, P+V*H, P-U*W}, A, 1.6f);
			};
			const FVector2f Seal = Hub - V * 332;
			Diamond(Seal, 14, 27, .9f);
			Diamond(Seal, 6, 13, .8f);
			Line({Seal - V*44, Seal - V*16}, .85f);
			Line({Seal + V*16, Seal + V*44}, .85f);
			int32 Count = 0;
			for (const FRow& Row : Rows)
				if (Row.Button.IsValid() && Row.Button->IsVisible()) ++Count;
			// Halfway between the logo or title and the first menu action.
			const float Offset = Layout == ELayout::Victory ? LogoHeight * .5f : 27.f;
			const FVector2f Divider = Hub + V * (Offset - Count * ActionHeight * .5f);
			Diamond(Divider, 9, 9, .94f);
			for (float Side : {-1.f,1.f})
			{
				const FVector2f D = U * Side;
				Line({Seal + D*14, Seal + D*28 - V*10, Seal + D*24, Seal + D*43},.68f);
				Line({Divider+D*9, Divider+D*27},.9f);
				Diamond(Divider+D*30, 4, 4, .93f);
				Line({Divider+D*34, Divider+D*65},.7f);
				Line({Divider+D*38-V*4, Divider+D*85-V*4},.45f);
				const FVector2f Start = Divider + D*65;
				FSlateDrawElement::MakeGradient(Out, Layer+2,
					G.ToPaintGeometry(FVector2f(198*S, 1.5f*S), FSlateLayoutTransform(Start + U*(Side < 0 ? -198.f : 0.f))),
					{{FVector2f(0,0), Side < 0 ? FLinearColor::Transparent : Gold},
					 {FVector2f(198*S,0), Side < 0 ? Gold : FLinearColor::Transparent}}, Orient_Vertical);
			}
			Diamond(Hub + V*332, 6, 10, .65f);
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
	ELayout Layout = ELayout::Main;
	float Blackout = 0.f;
	TWeakObjectPtr<UWidget> Title;
	TArray<FRow> Rows;
	TWeakObjectPtr<UButton> Preset, LastHover, LastSelection;
	TWeakObjectPtr<UWidget> Details;
	TWeakObjectPtr<UTextBlock> Hint;
	FText LastLevel;
	double HintUntil = 0.;
};
