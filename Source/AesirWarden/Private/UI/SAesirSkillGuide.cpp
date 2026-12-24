// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "UI/SAesirSkillGuide.h"
#include "Audio/AesirEncounterAudioSubsystem.h"

#include "EnhancedActionKeyMapping.h"
#include "EnhancedPlayerInput.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "InputAction.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateRenderer.h"
#include "GameFramework/PlayerController.h"
#include "Framework/AesirCombatPrototypePlayerController.h"
#include "Services/Companion/CompanionCombatSubsystem.h"
#include "Engine/GameInstance.h"

#define LOCTEXT_NAMESPACE "AesirSkillGuide"

void SAesirSkillGuide::Update(APlayerController* PC, const AAesirCombatTutorial* Lesson,
	const FSlateFontInfo& InFont, float Delta)
{
	const EFocus Current = Lesson ? Lesson->GetGuideFocus() : EFocus::None;
	const float Before = Presentation.Progress;
	const bool bToggle = PC && PC->WasInputKeyJustPressed(EKeys::P);
	Presentation.Update(Delta, PC != nullptr, Current != EFocus::None, bToggle);
	if (bToggle)
		UAesirEncounterAudioSubsystem::PlayUI(PC->GetWorld(),
			Presentation.IsOpen() ? EAesirAudioCue::UIConfirm : EAesirAudioCue::UIBack);
	const bool bTransition = Before != Presentation.Progress;
	if (bTransition) Invalidate(EInvalidateWidgetReason::Paint);
	if (!PC || !Presentation.IsOpen()) return;
	RefreshIn -= Delta;
	if (Current != Focus || Before == 0.f || RefreshIn <= 0.f)
	{
		Focus = Current;
		Typeface = InFont;
		RefreshRows(*PC, Lesson);
		RefreshIn = .25f;
		Invalidate(EInvalidateWidgetReason::Paint);
	}
}

void SAesirSkillGuide::RefreshRows(const APlayerController& PC, const AAesirCombatTutorial* Lesson)
{
	const auto* Input = Cast<UEnhancedPlayerInput>(PC.PlayerInput);
	const auto Resolve = [Input](FName Action)
	{
		if (Input)
		{
			for (const auto& M : Input->GetEnhancedActionMappingsView())
				if (M.Action && M.Action->GetFName() == Action && M.Key.IsValid() && !M.Key.IsGamepadKey())
					return M.Key;
		}
		return FKey();
	};
	const FKey Light = Resolve(TEXT("IA_LightAttack"));
	const FKey Heavy = Resolve(TEXT("IA_HeavyAttack"));
	const FKey Block = Resolve(TEXT("IA_Guard"));
	const FKey Evade = Resolve(TEXT("IA_Evade"));
	const FKey Jump = Resolve(TEXT("IA_Jump"));

	Title = LOCTEXT("Guide", "战斗技巧");
	if (Focus == EFocus::Incoming) Title = LOCTEXT("Incoming", "援兵将至");
	if (Focus == EFocus::Duel) Title = LOCTEXT("Duel", "桥头守卫");
	Rows.Reset();
	auto Add = [this](FText Name, TArray<FKey> Keys, bool bActive = false, FText Hold = FText::GetEmpty())
	{
		if (!Keys.ContainsByPredicate([](const FKey& K) { return !K.IsValid(); }))
			Rows.Add(FRow{ MoveTemp(Name), MoveTemp(Keys), bActive, MoveTemp(Hold) });
	};
	Add(LOCTEXT("Light", "轻击"), {Light}, Focus == EFocus::Strike);
	Add(LOCTEXT("Heavy", "重击"), {Heavy});
	Add(LOCTEXT("Combo", "混合连击"), {Light, Heavy, Heavy}, Focus == EFocus::Finish);
	Add(LOCTEXT("Charge", "蓄力攻击"), {Heavy}, false, LOCTEXT("Hold", "长按"));
	const bool bManual = Focus == EFocus::None;
	Add(bManual ? LOCTEXT("ParryCue", "金盾 · 精准格挡") : LOCTEXT("Block", "格挡"), {Block}, Focus == EFocus::Defend);
	Add(bManual ? LOCTEXT("DodgeCue", "红闪电 · 闪避") : LOCTEXT("Evade", "闪避"), {Evade}, Focus == EFocus::Defend);
	Add(LOCTEXT("Roll", "翻滚"), {Evade, Evade});
	Add(LOCTEXT("Jump", "跳跃"), {Jump});
	if (bManual)
	{
		Add(LOCTEXT("Counter", "蓝条 · 趁势追击"), {Light});
		Add(LOCTEXT("KneelExecute", "跪地后 · 处决"), {EKeys::One});
		const auto* Controller = Cast<AAesirCombatPrototypePlayerController>(&PC);
		const auto* GI = PC.GetGameInstance();
		const auto* Companion = GI ? GI->GetSubsystem<UCompanionCombatSubsystem>() : nullptr;
		if (Controller && Companion && Companion->CanShowPoiseBurst())
			Add(Companion->IsPoiseBurstPending() ? LOCTEXT("Disarm", "取消待命") : LOCTEXT("Arm", "艾莉 · 破韧爆破"),
				{Controller->GetCompanionPoiseBurstKey()});
	}
	if (Lesson && Focus != EFocus::None && Focus != EFocus::Incoming)
	{
		if (Focus != EFocus::Duel)
			Add(Lesson->IsGuardChallengeQueued() ? LOCTEXT("Disable", "跳过第二轮") : LOCTEXT("Enable", "开启第二轮"),
				{Lesson->GetGuardChallengeKey()});
		const FText Hold = LOCTEXT("Long", "长按 0.75 秒");
		Add(LOCTEXT("Retry", "重练"), {Lesson->GetRetryKey()}, false, Hold);
		Add(LOCTEXT("Skip", "跳过教学"), {Lesson->GetSkipKey()}, false, Hold);
	}
	Add(LOCTEXT("Close", "收起"), {EKeys::P});
}

int32 SAesirSkillGuide::OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&,
	FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool) const
{
	const FVector2f Size(Geometry.GetLocalSize());
	if (Presentation.Progress <= 0.f || Rows.IsEmpty() || Size.X <= 0 || Size.Y <= 0) return Layer;
	const float Alpha = FMath::SmoothStep(0.f, 1.f, Presentation.Progress);
	const float Scale = FMath::Min(Size.X / 1920.f, Size.Y / 1080.f);
	const float H = 108.f + Rows.Num() * 43.f;
	const FVector2f Origin(Size.X * .95f - 420.f * Scale + (1.f - Alpha) * 520.f * Scale,
		Size.Y * .445f - H * Scale * .5f);
	const float Opacity = Alpha * Style.GetColorAndOpacityTint().A;
	auto Canvas = [&](float X, float Y, float W, float Height)
	{
		return Geometry.ToPaintGeometry(FVector2f(W, Height), FSlateLayoutTransform(Scale, Origin + FVector2f(X,Y) * Scale));
	};
	const FLinearColor Ivory(.94f,.9f,.78f,Opacity);
	const FLinearColor Gold(1.f,.73f,.32f,Opacity);
	const FLinearColor Brass(.85f,.60f,.29f,.82f*Opacity);
	const FLinearColor Ink(.005f,.013f,.021f,.84f*Opacity);
	auto Band = [&](float Y, float Height, FLinearColor Tint)
	{
		const FLinearColor Clear(Tint.R,Tint.G,Tint.B,0.f);
		FSlateDrawElement::MakeGradient(Out, Layer, Canvas(-46,Y,502,Height),
			{{FVector2f(0,0),Clear}, {FVector2f(73,0),Tint}, {FVector2f(434,0),Tint},
			{FVector2f(502,0),Clear}}, Orient_Vertical);
	};
	Band(0,H,Ink);
	Band(69,1,Brass);
	Band(H-65,1,Brass);
	const auto Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
	auto Text = [&](const FText& Value, float X, float Y, int32 Pt, FLinearColor Tint, float Align, float Limit)
	{
		FSlateFontInfo Font = Typeface;
		Font.Size = Pt;
		Font.LetterSpacing = 55;
		FVector2f Extent(Measure->Measure(Value, Font));
		if (Extent.X > Limit)
		{
			Font.Size = FMath::Max(9, FMath::FloorToInt(Pt * Limit / Extent.X));
			Extent = FVector2f(Measure->Measure(Value, Font));
		}
		FSlateDrawElement::MakeText(Out, Layer+2, Canvas(X-Align*Extent.X,Y-.5f*Extent.Y,Extent.X,Extent.Y),
			Value, Font, ESlateDrawEffect::None, Tint);
	};
	auto Stroke = [&](TArray<FVector2f> Points, FLinearColor Tint, float Thickness = 1.4f)
	{
		FSlateDrawElement::MakeLines(Out, Layer+1, Canvas(0,0,420,H), MoveTemp(Points),
			ESlateDrawEffect::None, Tint, true, Thickness);
	};
	auto Diamond = [&](float X, float Y)
	{
		Stroke({{X-5,Y},{X,Y-7},{X+5,Y},{X,Y+7},{X-5,Y}}, Gold);
	};
	Text(Title,210,36,21,Gold,.5f,155);
	for (float Side : {-1.f,1.f})
	{
		Diamond(210+Side*84,36);
		Stroke({{210+Side*98,36},{210+Side*158,36}}, Brass);
	}

	for (int32 I = 0; I < Rows.Num(); ++I)
	{
		const FRow& Row = Rows[I];
		const float Y = 94.f + I*43.f + (I == Rows.Num()-1 ? 10.f : 0.f);
		const FLinearColor Tint = Row.bHighlight ? Gold : Ivory;
		if (Row.bHighlight)
		{
			Band(Y-20,40,FLinearColor(.84f,.48f,.14f,.17f*Opacity));
			Diamond(11,Y);
		}
		Text(Row.Label,32,Y,17,Tint,0,139);
		float Right = 390.f;
		for (int32 J = Row.Keys.Num()-1; J >= 0; --J)
		{
			const FKey Key = Row.Keys[J];
			const bool bMouse = Key == EKeys::LeftMouseButton || Key == EKeys::RightMouseButton ||
				Key == EKeys::MiddleMouseButton;
			const bool bShift = Key == EKeys::LeftShift || Key == EKeys::RightShift;
			const FText Cap = bShift ? LOCTEXT("Shift","Shift") :
				Key == EKeys::SpaceBar ? LOCTEXT("Space","Space") : Key.GetDisplayName(false);
			const float W = bMouse ? 25.f : Cap.ToString().Len() > 1 ? (Row.Keys.Num() == 3 ? 53.f : 80.f) : 35.f;
			const float L = Right-W, X = Right-W*.5f;
			if (bMouse)
			{
				Stroke({{L,Y+5},{L,Y-8},{L+3,Y-14},{X,Y-16},{Right-3,Y-14},{Right,Y-8},{Right,Y+5},
					{Right-3,Y+12},{X,Y+16},{L+3,Y+12},{L,Y+5}}, Tint,1.8f);
				Stroke({{L,Y-1},{Right,Y-1}},Tint);
				Stroke({{X,Y-15},{X,Y-1}},Tint);
				const float Button = Key == EKeys::MiddleMouseButton ? X : X + (Key == EKeys::LeftMouseButton ? -6.f : 6.f);
				Stroke({{Button,Y-11},{Button,Y-4}}, Gold,7.f);
			}
			else
			{
				Stroke({{L+3,Y-15},{Right-3,Y-15},{Right,Y-12},{Right,Y+12},{Right-3,Y+15},
					{L+3,Y+15},{L,Y+12},{L,Y-12},{L+3,Y-15}},Brass);
				Text(Cap,X,Y,15,Tint,.5f,W-6);
			}
			Right = L - 17.f;
			if (J > 0) Stroke({{L-11,Y-3},{L-7,Y},{L-11,Y+3}}, Brass);
		}
		if (!Row.Hold.IsEmpty()) Text(Row.Hold,Right,Y,14,Gold,1.f,Right-176.f);
	}
	return Layer+2;
}

#undef LOCTEXT_NAMESPACE
