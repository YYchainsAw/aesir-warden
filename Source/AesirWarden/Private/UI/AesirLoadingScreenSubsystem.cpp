// Copyright (c) 2026 YYchainsaw. All rights reserved.

#include "UI/AesirLoadingScreenSubsystem.h"
#include "AesirWarden.h"
#include "Animation/AnimationAsset.h"
#include "Engine/Engine.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Font.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "MoviePlayer.h"
#include "NiagaraSystem.h"
#include "Rendering/DrawElements.h"
#include "Rendering/SlateRenderer.h"
#include "Sound/SoundWave.h"
#include "Styling/CoreStyle.h"
#include "UObject/UObjectHash.h"
#include "Widgets/SLeafWidget.h"

#define LOCTEXT_NAMESPACE "AesirLoading"
namespace
{
TAutoConsoleVariable<int32> CVarKeepReloadAssets(
	TEXT("Aesir.Retry.KeepCombatAssets"), 1,
	TEXT("Keep resident combat assets across same-map reload GC. 0 restores mesh-only travel."));

// Use the class hash rather than traversing actor references. In particular, dynamic
// montages and component templates may point back to the retiring world.
int32 KeepReloadAssetsOfClass(UClass* Class, TArray<TObjectPtr<UObject>>& Assets)
{
	const int32 Before = Assets.Num();
	ForEachObjectOfClass(Class, [&Assets](UObject* Asset)
	{
		if (!IsValid(Asset) || !Asset->HasAnyFlags(RF_WasLoaded) || !Asset->IsAsset()) return;
		const UPackage* Package = Cast<UPackage>(Asset->GetOuter());
		if (!Package || Package->HasAnyPackageFlags(PKG_ContainsMap | PKG_PlayInEditor) ||
			!Package->GetName().StartsWith(TEXT("/Game/"))) return;
		Assets.Add(Asset);
	}, true, RF_ClassDefaultObject | RF_Transient | RF_NeedLoad | RF_NeedPostLoad |
		RF_NeedPostLoadSubobjects | RF_BeginDestroyed | RF_FinishDestroyed, EInternalObjectFlags_AsyncLoading);
	return Assets.Num() - Before;
}

FText LoadingHint(int32 Index)
{
	static const FText Tips[] = {
		LOCTEXT("Guide", "按 P 查看或收起战斗技巧。"),
		LOCTEXT("Evade", "按 Shift 闪避，在闪避中再次按下可翻滚。"),
		LOCTEXT("Heavy", "长按鼠标右键蓄力，松开后发动重击。"),
		LOCTEXT("Parry", "在攻击即将命中时格挡，抓住反击的机会。"),
		LOCTEXT("Execute", "等待首领跪地，出现提示后按 1 处决。")
	};
	return Tips[Index % UE_ARRAY_COUNT(Tips)];
}

// All font measurement and hint selection happen before the loading thread starts.
class SAesirLoadingScreen final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SAesirLoadingScreen) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&, const FText& Text, const FSlateFontInfo& Typeface)
	{
		Hint = Text;
		Font = Typeface;
		Extent = FVector2f(FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Hint, Font));
		White = FCoreStyle::Get().GetBrush("WhiteBrush");
		SetVisibility(EVisibility::HitTestInvisible);
		ForceVolatile(true);
	}

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1., 1.); }

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& Geometry, const FSlateRect&,
		FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool) const override
	{
		const FVector2f Size(Geometry.GetLocalSize());
		if (Size.X <= 0.f || Size.Y <= 0.f) return Layer;
		FSlateDrawElement::MakeBox(Out, Layer, Geometry.ToPaintGeometry(), White, ESlateDrawEffect::None, FLinearColor::Black);
		const float Scale = FMath::Min3(Size.X / 1600.f, Size.Y / 900.f, Size.X / (Extent.X + 320.f));
		const FVector2f Canvas = Size / Scale;
		const FVector2f Center = Canvas * .5f;
		auto Paint = [&](FVector2f At, FVector2f Dimensions)
		{
			return Geometry.ToPaintGeometry(Dimensions, FSlateLayoutTransform(Scale, At * Scale));
		};
		const FLinearColor Gold(.89f,.62f,.27f);
		const FLinearColor Ivory(.88f,.82f,.68f);
		const auto Whole = Paint(FVector2f::ZeroVector, Canvas);
		auto Line = [&](TArray<FVector2f> Points, FLinearColor Tint, float Thickness)
		{
			FSlateDrawElement::MakeLines(Out, Layer + 1, Whole, MoveTemp(Points), ESlateDrawEffect::None, Tint, true, Thickness);
		};
		FSlateDrawElement::MakeText(Out, Layer + 1, Paint(Center - Extent * .5f, Extent), Hint, Font,
			ESlateDrawEffect::None, Ivory);
		for (float Side : {-1.f, 1.f})
		{
			const float X = Center.X + Side * (Extent.X * .5f + 24.f);
			const float Y = Center.Y;
			Line({{X,Y-5},{X+5,Y},{X,Y+5},{X-5,Y},{X,Y-5}}, Gold, 1.3f);
			Line({{X+Side*11,Y},{X+Side*80,Y}}, Gold.CopyWithNewOpacity(.54f), 1.f);
		}

		// The game clock stops during travel. Slate keeps painting against real time.
		const FVector2f Pivot = Canvas - FVector2f(66.f, 59.f);
		const float Angle = static_cast<float>(FMath::Fmod(FPlatformTime::Seconds(), 1.1) * (2. * UE_DOUBLE_PI / 1.1));
		auto Point = [&](float A) { return Pivot + FVector2f(FMath::Cos(A), FMath::Sin(A)) * 15.f; };
		for (int32 I = 0; I < 48; ++I)
		{
			const float T = float(I) / 48.f;
			const float A = Angle + 2.f * UE_PI * T;
			Line({Point(A), Point(A + 2.f * UE_PI / 48.f)}, Gold.CopyWithNewOpacity(.12f + .88f * T * T), 2.5f);
		}
		return Layer + 1;
	}

private:
	FText Hint;
	FSlateFontInfo Font;
	FVector2f Extent = FVector2f::ZeroVector;
	const FSlateBrush* White = nullptr;
};
}

void UAesirLoadingScreenSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (IsRunningDedicatedServer() || IsRunningCommandlet()) return;
	FCoreUObjectDelegates::PreLoadMapWithContext.AddUObject(this, &ThisClass::BeforeMap);
	FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &ThisClass::AfterMap);
}

void UAesirLoadingScreenSubsystem::Deinitialize()
{
	FCoreUObjectDelegates::PreLoadMapWithContext.RemoveAll(this);
	FCoreUObjectDelegates::PostLoadMapWithWorld.RemoveAll(this);
	ClearOverlay();
	Super::Deinitialize();
}

TSharedRef<SWidget> UAesirLoadingScreenSubsystem::BuildScreen()
{
	if (!MenuFont)
		MenuFont = LoadObject<UFont>(nullptr, TEXT("/Game/Aesir/UI/Fonts/F_MenuSerif.F_MenuSerif"), nullptr, LOAD_NoWarn);
	FSlateFontInfo Font = MenuFont ? FSlateFontInfo(MenuFont.Get(), 18, TEXT("Regular")) :
		FCoreStyle::GetDefaultFontStyle("Regular", 18);
	Font.LetterSpacing = 42;
	return SNew(SAesirLoadingScreen, LoadingHint(TipIndex), Font);
}

void UAesirLoadingScreenSubsystem::BeginReload(bool bRetry)
{
	if (!FSlateApplication::IsInitialized() || IsRunningDedicatedServer()) return;
	// The overlay may already be up when travel is requested.
	bRetryRequested |= bRetry;
	if (ReloadRequestedAt == 0.) ReloadRequestedAt = FPlatformTime::Seconds();
	if (bLoading) return;
	bLoading = true;
	++TipIndex;
	if (auto* Client = GetGameInstance()->GetGameViewportClient())
	{
		Viewport = Client;
		Overlay = BuildScreen();
		Client->AddViewportWidgetContent(Overlay.ToSharedRef(), 10000);
	}
	UE_LOG(LogAesirWarden, Display, TEXT("LOADING_OVERLAY begin tip=%d"), TipIndex);
}

void UAesirLoadingScreenSubsystem::BeforeMap(const FWorldContext& Context, const FString& Name)
{
	if (Context.OwningGameInstance != GetGameInstance() || !FSlateApplication::IsInitialized()) return;
	// OpenLevel collects the old world before it loads the same map again. Keep its
	// standalone meshes alive just across that collection so their render and collision
	// data can be reused. Level-owned and runtime meshes must go away with the world.
	UWorld* World = Context.World();
	if (bLoading && World && UWorld::RemovePIEPrefix(World->GetOutermost()->GetName()) == Name)
	{
		ReloadBeganAt = FPlatformTime::Seconds();
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			It->ForEachComponent<UStaticMeshComponent>(false, [this](UStaticMeshComponent* Component)
			{
				UStaticMesh* Mesh = Component->GetStaticMesh();
				if (IsValid(Mesh) && Mesh->IsAsset() && Mesh->GetOuter()->IsA<UPackage>() &&
					!Mesh->HasAnyFlags(RF_Transient) && !Mesh->GetOutermost()->HasAnyPackageFlags(PKG_ContainsMap))
				{
					ReloadMeshes.Add(Mesh);
				}
			});
		}
		UE_LOG(LogAesirWarden, Verbose, TEXT("LOADING_SCREEN retained meshes=%d"), ReloadMeshes.Num());
		// A menu return and a restart rebuild the same world and its character assets.
		if (ReloadRequestedAt > 0. && Context.WorldType == EWorldType::Game)
		{
			// Retain no actors, generated classes, live effects or running animation state.
			// Under memory pressure let GC reclaim the additional assets as usual.
			const auto Pressure = FPlatformMemory::GetStats().GetMemoryPressureStatus();
			using EPressure = FGenericPlatformMemoryStats::EMemoryPressureStatus;
			const bool bKeep = CVarKeepReloadAssets.GetValueOnGameThread() != 0 &&
				Pressure != EPressure::Warning && Pressure != EPressure::Critical;
			const int32 Characters = bKeep ? KeepReloadAssetsOfClass(USkeletalMesh::StaticClass(), ReloadAssets) : 0;
			const int32 Animations = bKeep ? KeepReloadAssetsOfClass(UAnimationAsset::StaticClass(), ReloadAssets) : 0;
			const int32 Effects = bKeep ? KeepReloadAssetsOfClass(UNiagaraSystem::StaticClass(), ReloadAssets) : 0;
			const int32 Sounds = bKeep ? KeepReloadAssetsOfClass(USoundWave::StaticClass(), ReloadAssets) : 0;
			UE_LOG(LogAesirWarden, Display,
				TEXT("%s_CACHE enabled=%d static=%d skeletal=%d anim=%d niagara=%d audio=%d collect_ms=%.2f"),
				bRetryRequested ? TEXT("RETRY") : TEXT("RELOAD"),
				bKeep, ReloadMeshes.Num(), Characters, Animations, Effects, Sounds,
				(FPlatformTime::Seconds() - ReloadBeganAt) * 1000.);
		}
	}
	// PIE keeps the viewport overlay. Standalone uses the threaded movie player during blocking work.
	if (!IsMoviePlayerEnabled()) return;
	IGameMoviePlayer* Player = GetMoviePlayer();
	if (!Player || !Player->IsInitialized() || Player->IsMovieCurrentlyPlaying() || Player->LoadingScreenIsPrepared()) return;
	if (!bLoading)
	{
		if (Context.WorldType != EWorldType::Game || Name != TEXT("/Game/Main")) return;
		bLoading = true;
		++TipIndex;
	}
	FLoadingScreenAttributes Screen;
	Screen.WidgetLoadingScreen = BuildScreen();
	Screen.bAutoCompleteWhenLoadingCompletes = true;
	Screen.bWaitForManualStop = false;
	Screen.bMoviesAreSkippable = false;
	Screen.MinimumLoadingScreenDisplayTime = 0.f;
	Player->SetupLoadingScreen(Screen);
	UE_LOG(LogAesirWarden, Display, TEXT("LOADING_SCREEN map=%s tip=%d"), *Name, TipIndex);
}

void UAesirLoadingScreenSubsystem::AfterMap(UWorld* Loaded)
{
	if (!bLoading || (Loaded && Loaded->GetGameInstance() != GetGameInstance())) return;
	if (ReloadRequestedAt > 0. && ReloadBeganAt > 0.)
	{
		const double Now = FPlatformTime::Seconds();
		UE_LOG(LogAesirWarden, Display,
			TEXT("%s_LOAD success=%d assets=%d travel_ms=%.2f total_ms=%.2f"),
			bRetryRequested ? TEXT("RETRY") : TEXT("RELOAD"),
			Loaded != nullptr, ReloadAssets.Num(), (Now - ReloadBeganAt) * 1000., (Now - ReloadRequestedAt) * 1000.);
	}
	UE_LOG(LogAesirWarden, Display, TEXT("LOADING_SCREEN end world=%s"), *GetNameSafe(Loaded));
	ClearOverlay();
}

void UAesirLoadingScreenSubsystem::ClearOverlay()
{
	if (Viewport.IsValid() && Overlay) Viewport->RemoveViewportWidgetContent(Overlay.ToSharedRef());
	ReloadMeshes.Empty();
	ReloadAssets.Empty();
	bRetryRequested = false;
	ReloadRequestedAt = ReloadBeganAt = 0.;
	Viewport.Reset();
	Overlay.Reset();
	bLoading = false;
}

#undef LOCTEXT_NAMESPACE
