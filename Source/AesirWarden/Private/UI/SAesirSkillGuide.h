// Copyright (c) 2026 YYchainsAw. All rights reserved.

#pragma once

#include "CoreMinimal.h"
#include "Framework/Flow/AesirCombatTutorial.h"
#include "Widgets/SLeafWidget.h"

class APlayerController;

/** Only the first encounter opens automatically. P always takes priority over the timer. */
struct FAesirSkillGuideVisibility
{
	bool bIntroduced = false;
	bool bPinned = false;
	float Remaining = 0.f;
	float Progress = 0.f;

	bool IsOpen() const { return bPinned || Remaining > 0.f; }

	void Update(float Delta, bool bGameplay, bool bTraining, bool bToggle)
	{
		if (!bGameplay)
		{
			Progress = 0.f;
			return;
		}
		if (bToggle)
		{
			bIntroduced = true;
			bPinned = !IsOpen();
			Remaining = 0.f;
		}
		else if (bTraining && !bIntroduced)
		{
			bIntroduced = true;
			Remaining = 8.f;
		}
		else if (!bTraining) Remaining = 0.f;
		else if (Progress >= 1.f) Remaining = FMath::Max(Remaining - Delta, 0.f);

		Progress = FMath::FInterpConstantTo(Progress, IsOpen() ? 1.f : 0.f, Delta, 4.f);
	}
};

/** Painted above the authored HUD, never consumes pointer or keyboard focus. */
class SAesirSkillGuide final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SAesirSkillGuide) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&) { SetVisibility(EVisibility::HitTestInvisible); }
	void Update(APlayerController* PC, const AAesirCombatTutorial* Lesson, const FSlateFontInfo& InFont, float Delta);
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& Clip,
		FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bEnabled) const override;

private:
	using EFocus = AAesirCombatTutorial::EFocus;
	struct FRow
	{
		FText Label;
		TArray<FKey> Keys;
		bool bHighlight = false;
		FText Hold;
	};
	void RefreshRows(const APlayerController& PC, const AAesirCombatTutorial* Lesson);
	TArray<FRow> Rows;
	FAesirSkillGuideVisibility Presentation;
	FSlateFontInfo Typeface;
	FText Title;
	EFocus Focus = EFocus::None;
	float RefreshIn = 0.f;
};
