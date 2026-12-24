// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirBossArenaPlatform.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SphereComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/Pawn.h"

namespace
{
constexpr double ArenaWidth = 1640.;
constexpr double Depth = 1800.;
constexpr double WallThickness = 72.;
constexpr double SideX = (ArenaWidth - WallThickness) * .5;
constexpr double EndY = (Depth - WallThickness) * .5;

// The modular arch and coping stones have an end pivot. Align the visible center
// of every piece, even when reversing alternate stones to break up repetition.
void Place(UInstancedStaticMeshComponent* Group, FVector Center, FVector Size, double Yaw = 0.)
{
	if (!Group || !Group->GetStaticMesh()) return;
	const auto& Bounds = Group->GetStaticMesh()->GetBounds();
	const FVector Scale = Size / (Bounds.BoxExtent * 2.).ComponentMax(FVector(.01));
	const FRotator Rotation(0., Yaw, 0.);
	Group->AddInstance(FTransform(Rotation, Center - Rotation.RotateVector(Bounds.Origin * Scale), Scale));
}
}

AAesirBossArenaPlatform::AAesirBossArenaPlatform()
{
	USceneComponent* PlatformRoot = CreateDefaultSubobject<USceneComponent>(TEXT("PlatformRoot"));
	PlatformRoot->SetMobility(EComponentMobility::Static);
	SetRootComponent(PlatformRoot);

	// Bound the grade to the deck, including the introduction and finish cameras.
	auto* Bounds = CreateDefaultSubobject<USphereComponent>(TEXT("VaultBounds"));
	Bounds->SetupAttachment(PlatformRoot);
	Bounds->InitSphereRadius(1510.f);
	// The post-process volume queries its parent shape in the physics scene.
	// Supply a query shape without ever blocking traces, pawns or the camera.
	Bounds->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Bounds->SetCollisionResponseToAllChannels(ECR_Ignore);
	Bounds->SetGenerateOverlapEvents(false);
	Bounds->SetCanEverAffectNavigation(false);
	auto* Grade = CreateDefaultSubobject<UPostProcessComponent>(TEXT("VaultGrade"));
	Grade->SetupAttachment(Bounds);
	Grade->bUnbound = false;
	Grade->BlendRadius = 200.f;
	Grade->Priority = 1000.f;
	auto& Look = Grade->Settings;
	Look.bOverride_ColorGain = true;
	Look.ColorGain = FVector4(.98, 1., .975, 1.);
	Look.bOverride_SceneColorTint = true;
	Look.SceneColorTint = FLinearColor(.46f, .535f, .545f);
	Look.bOverride_ColorContrast = true;
	Look.ColorContrast = FVector4(1.015, 1.015, 1.015, 1.);
	Look.bOverride_VignetteIntensity = true;
	Look.VignetteIntensity = .46f;
	Look.bOverride_BloomIntensity = true;
	Look.BloomIntensity = .54f;


	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Paving(TEXT(
		"/Game/MS/Surfaces/Roman_Stone_Floor_thsjdfxq/MI_Roman_Stone_Floor_thsjdfxq_1.MI_Roman_Stone_Floor_thsjdfxq_1"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Limestone(TEXT(
		"/Game/MS/Surfaces/Limestone_ue2pfetc/MI_Limestone_ue2pfetc__ChambreofDoom1.MI_Limestone_ue2pfetc__ChambreofDoom1"));

	auto AddStone = [this, PlatformRoot](FName Name, const FVector& Center, const FVector& Size,
		UMaterialInterface* Material, bool bBlocks)
	{
		UStaticMeshComponent* Stone = CreateDefaultSubobject<UStaticMeshComponent>(Name);
		Stone->SetupAttachment(PlatformRoot);
		Stone->SetMobility(EComponentMobility::Static);
		Stone->SetStaticMesh(Cube.Object);
		if (Material)
		{
			Stone->SetMaterial(0, Material);
		}
		Stone->SetRelativeLocation(Center);
		Stone->SetRelativeScale3D(Size / 100.0);
		Stone->SetCollisionProfileName(bBlocks ? UCollisionProfile::BlockAll_ProfileName : UCollisionProfile::NoCollision_ProfileName);
		Stone->SetCanEverAffectNavigation(bBlocks);
	};

	constexpr int32 TileCount = 4;
	const double TileWidth = ArenaWidth / TileCount;
	const double TileDepth = Depth / TileCount;
	AddStone(TEXT("Foundation"), FVector(0, 0, -82), FVector(ArenaWidth, Depth, 164), Limestone.Object, true);
	for (int32 Row = 0; Row < TileCount; ++Row)
	{
		for (int32 Column = 0; Column < TileCount; ++Column)
		{
			const FName TileName(*FString::Printf(TEXT("Paver_%d_%d"), Row, Column));
			const FVector Center((Column + 0.5) * TileWidth - ArenaWidth * 0.5,
				(Row + 0.5) * TileDepth - Depth * 0.5, -3);
			AddStone(TileName, Center, FVector(TileWidth - 3, TileDepth - 3, 8), Paving.Object, false);
		}
	}

	constexpr double WallHeight = 158.0;
	AddStone(TEXT("WestWall"), FVector(-SideX, 0, WallHeight * 0.5), FVector(WallThickness, Depth, WallHeight), Limestone.Object, true);
	AddStone(TEXT("EastWall"), FVector(SideX, 0, WallHeight * 0.5), FVector(WallThickness, Depth, WallHeight), Limestone.Object, true);
	AddStone(TEXT("SouthWall"), FVector(0, -EndY, WallHeight * 0.5), FVector(ArenaWidth, WallThickness, WallHeight), Limestone.Object, true);
	AddStone(TEXT("NorthWall"), FVector(0, EndY, WallHeight * 0.5), FVector(ArenaWidth, WallThickness, WallHeight), Limestone.Object, true);

	// An elevated eye can clear the parapet and put an exterior column between
	// the camera and the duel. Extend only the camera channel above the coping.
	for (int32 Edge = 0; Edge < 4; ++Edge)
	{
		auto* Rail = CreateDefaultSubobject<UBoxComponent>(*FString::Printf(TEXT("CameraRail_%d"), Edge));
		const bool bSide = Edge % 2 != 0;
		const FRotator Facing(0., 90. * Edge, 0.);
		Rail->SetupAttachment(PlatformRoot);
		Rail->SetMobility(EComponentMobility::Static);
		Rail->SetRelativeLocationAndRotation(Facing.RotateVector(FVector(0., bSide ? SideX : EndY, 382.)), Facing);
		Rail->InitBoxExtent(FVector((bSide ? Depth : ArenaWidth) * .5, 26., 232.));
		Rail->SetCanEverAffectNavigation(false);
		Rail->SetGenerateOverlapEvents(false);
		Rail->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Rail->SetCollisionResponseToAllChannels(ECR_Ignore);
		Rail->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
	}

	// Use the same explicit sampling disk as the campfire. Its flame shader expects
	// Niagara particle attributes and cannot be used on instanced stonework.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Disk(TEXT(
		"/Game/CustomAssets/Campfire/SM_CampfireEmissionDisk.SM_CampfireEmissionDisk"));
	// NS_Fire contains a light renderer which requires the editor element registry.
	// Resolve the menu's already-loaded system on arrival, after class initialization.
	HearthSystem = TSoftObjectPtr<UNiagaraSystem>(FSoftObjectPath(TEXT("/Game/NiagaraExamples/FX_Misc/NS_Fire.NS_Fire")));
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bAllowTickOnDedicatedServer = false;
	PrimaryActorTick.TickInterval = .35f;
	for (int32 Corner = 0; Corner < 4; ++Corner)
	{
		const FVector Position(Corner < 2 ? -SideX : SideX, Corner % 2 == 0 ? -EndY : EndY, 108);
		AddStone(*FString::Printf(TEXT("CornerPier_%d"), Corner), Position,
			FVector(146, 146, 216), Limestone.Object, true);

		UPointLightComponent* Light = CreateDefaultSubobject<UPointLightComponent>(*FString::Printf(TEXT("CornerLight_%d"), Corner));
		Light->SetupAttachment(PlatformRoot);
		Light->SetMobility(EComponentMobility::Movable);
		const FVector Brazier(Corner < 2 ? -495. : 495., Corner % 2 == 0 ? -EndY : EndY, 208.);
		Light->SetRelativeLocation(Brazier + FVector(0, Corner%2 ? -95 : 95, 58));
		Light->SetLightColor(FLinearColor(1.f, 0.37f, 0.095f));
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(31500.f);
		Light->SetAttenuationRadius(570.f);
		Light->SetCastShadows(false);

		auto* Surface = CreateDefaultSubobject<UStaticMeshComponent>(*FString::Printf(TEXT("Embers_%d"), Corner));
		Surface->SetupAttachment(PlatformRoot);
		Surface->SetMobility(EComponentMobility::Static);
		Surface->SetStaticMesh(Disk.Object);
		Surface->SetRelativeLocation(Brazier);
		Surface->SetRelativeScale3D(FVector(.72, .72, 1.));
		Surface->SetCastShadow(false);
		Surface->SetVisibility(false);
		Surface->SetHiddenInGame(true);
		Surface->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Surface->SetCanEverAffectNavigation(false);
		auto* Fire = CreateDefaultSubobject<UNiagaraComponent>(*FString::Printf(TEXT("Hearth_%d"), Corner));
		Fire->SetupAttachment(Surface);
		Fire->SetAutoActivate(false);
		Hearths.Add(Fire);
	}

	// Cool rim behind the staging mark separates the raised greatsword from the arch.
	auto* Rim = CreateDefaultSubobject<UPointLightComponent>(TEXT("SanctuaryRim"));
	Rim->SetupAttachment(PlatformRoot);
	Rim->SetMobility(EComponentMobility::Movable);
	Rim->SetRelativeLocation(FVector(-85, EndY - 65, 402));
	Rim->SetLightColor(FLinearColor(.23f, .58f, .85f));
	Rim->SetIntensityUnits(ELightUnits::Candelas);
	Rim->SetIntensity(10800.f);
	Rim->SetAttenuationRadius(675.f);
	Rim->SetCastShadows(false);

	auto Batch = [this, PlatformRoot](FName Name, UStaticMesh* Mesh)
	{
		auto* Group = CreateDefaultSubobject<UInstancedStaticMeshComponent>(Name);
		Group->SetupAttachment(PlatformRoot);
		Group->SetMobility(EComponentMobility::Static);
		Group->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
		Group->SetCanEverAffectNavigation(false);
		Group->SetStaticMesh(Mesh);
		return Group;
	};
	static ConstructorHelpers::FObjectFinder<UStaticMesh> StoneworkMesh(TEXT(
		"/Game/MS/3D/Modular_ChurchRuin_Stone_Kit_yh3kddhiy/SM_Modular_ChurchRuin_Stone_Kit_yh3kddhiy_00_N1.SM_Modular_ChurchRuin_Stone_Kit_yh3kddhiy_00_N1"));
	Stonework = Batch(TEXT("ArenaStonework"), StoneworkMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> FlagsMesh(TEXT(
		"/Game/MS/3D/Medieval_ChurchRuin_Floor_Slab_Stone_xjvkfbega/SM_Medieval_Floor_Slab_Stone_xjvkfbega_01_N1.SM_Medieval_Floor_Slab_Stone_xjvkfbega_01_N1"));
	Flags = Batch(TEXT("ArenaFlags"), FlagsMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> ColumnsMesh(TEXT(
		"/Game/MS/3D/Roman_Column_wj3keakqx/SM_Roman_Column_wj3keakqx_00_N1.SM_Roman_Column_wj3keakqx_00_N1"));
	Columns = Batch(TEXT("ArenaColumns"), ColumnsMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> ArchesMesh(TEXT(
		"/Game/MS/3D/Modular_Church_Ruin_Stone_Arch_02_xjurabvs/SM_Modular_Church_Ruin_Stone_Arch_02_xjurabvs_00_N1.SM_Modular_Church_Ruin_Stone_Arch_02_xjurabvs_00_N1"));
	Arches = Batch(TEXT("ArenaArches"), ArchesMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> RubbleMesh(TEXT(
		"/Game/MS/3D/Limestone_Rubble_ubxbejwda/SM_Limestone_Rubble_N1.SM_Limestone_Rubble_N1"));
	Rubble = Batch(TEXT("ArenaRubble"), RubbleMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CliffsMesh(TEXT(
		"/Game/MS/3D/Quarry_Cliff_ubhvccfda/SM_Quarry_Cliff_ubhvccfda_00_N1.SM_Quarry_Cliff_ubhvccfda_00_N1"));
	Cliffs = Batch(TEXT("VaultCliffs"), CliffsMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CragsMesh(TEXT(
		"/Game/MS/3D/Limestone_Rocks_ubordbyda/SM_Limestone_Rocks_N1.SM_Limestone_Rocks_N1"));
	Crags = Batch(TEXT("VaultCrags"), CragsMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> ButtressesMesh(TEXT(
		"/Game/MS/3D/Medieval_Church_Ruin_Column_01_xjsofces/SM_Medieval_Church_Ruin_External_Column_01_xjsofces_N1.SM_Medieval_Church_Ruin_External_Column_01_xjsofces_N1"));
	Buttresses = Batch(TEXT("VaultButtresses"), ButtressesMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> TrimMesh(TEXT(
		"/Game/MS/3D/Medieval_ChurchRuin_Stone_02_xjuofeg/SM_Medieval__Decoration_Stone_02_xjuofeg_N1.SM_Medieval__Decoration_Stone_02_xjuofeg_N1"));
	Trim = Batch(TEXT("VaultTrim"), TrimMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> ChainsMesh(TEXT(
		"/Game/MS/3D/Rusty_Hanging_Chain_wcwsfgudw/SM_Rusty_Hanging_Chain_wcwsfgudw_00_N1.SM_Rusty_Hanging_Chain_wcwsfgudw_00_N1"));
	Chains = Batch(TEXT("VaultChains"), ChainsMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> PavementMesh(TEXT(
		"/Game/MS/3D/Medieval_Churchruin_Slab_Stone_Fine_09_xjvrcij/SM_Medieval_Slab_Stone_Fine_09_xjvrcij_N1.SM_Medieval_Slab_Stone_Fine_09_xjvrcij_N1"));
	Pavement = Batch(TEXT("VaultPavement"), PavementMesh.Object);
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Fire(TEXT(
		"/Game/CustomAssets/Campfire/MI_MenuCampfireFlames.MI_MenuCampfireFlames"));
	Pavement->SetCastShadow(false);
	FlameMaterial = Fire.Object;
	Flags->SetCastShadow(false);
}

void AAesirBossArenaPlatform::PreRegisterAllComponents()
{
	Super::PreRegisterAllComponents();
	// Main streams this placed actor. Populate once before registration, including
	// cooked loads that skip construction scripts. Keep the original collision hulls.
	if (!Stonework || Stonework->GetInstanceCount() || !Stonework->GetStaticMesh()) return;
	FRandomStream Wear(4081);
	for (int32 Side = 0; Side < 4; ++Side)
	{
		const double Yaw = Side * 90.;
		const double Radius = Side % 2 ? SideX : EndY;
		const double Span = 2. * (Side % 2 ? EndY : SideX);
		const FRotator Turn(0., Yaw, 0.);
		auto At = [&](double Along, double Out, double Height)
		{
			return Turn.RotateVector(FVector(Along, Radius + Out, Height));
		};
		// A staggered low parapet leaves sightlines through to the quarry.
		for (int32 Course = 0; Course < 4; ++Course)
		{
			const double Step = Span / 8.;
			for (double Left = -.5 * Span; Left < .5 * Span - 1.;)
			{
				const double Right = FMath::Min(.5 * Span, Left + (Left == -.5 * Span && Course % 2 ? .5 : 1.) * Step);
				Place(Stonework, At((Left + Right) * .5, Wear.FRandRange(-3,2), 19. + Course * 40.),
					FVector(Right - Left + 2., 88., 44.), Yaw + (Course % 2) * 180.);
				Left = Right;
			}
		}
		for (int32 I = -4; I <= 4; ++I)
		{
			Place(Stonework, At(I * Span / 9., 0., 163. + Wear.FRandRange(-2,2)),
				FVector(Span / 9., 99., 21.), Yaw + Wear.FRandRange(-1,1));
			if (I % 3 == 0)
				Place(Trim, At(I * Span / 9., -44., 91.), FVector(72., 17., 101.), Yaw);
			if (I && Wear.FRand() < .8f)
				Place(Rubble, At(I * Span / 9., -53., 2.), FVector(Wear.FRandRange(95,190), Wear.FRandRange(48,95), Wear.FRandRange(8,22)), Yaw + Wear.FRandRange(-14,14));
		}

		// One intact sanctuary axis. The two flanks have collapsed to different heights.
		const bool bIntact = Side % 2 == 0;
		const double Opening = Side == 0 ? 393. : 332.;
		const double Top = Side == 0 ? 596. : 504.;
		for (double S : {-1., 1.})
		{
			const double Height = bIntact ? Top : (S > 0 ? 376. : 239.) + Side * 38.;
			const double X = S * Opening;
			Place(Columns, At(X, 128., Height * .5), FVector(165.,165.,Height), Yaw);
			Place(Buttresses, At(X + S * 101., 140., Height * .29), FVector(116.,135.,Height*.61), Yaw+180.);
			for (int32 Tier = 0; Tier < 3; ++Tier)
				Place(Stonework, At(X,128.,Height-40.+Tier*25.), FVector(176.+Tier*16.,182.+Tier*12.,28.), Yaw);
			if (bIntact)
				Place(Chains, At(X-S*46., 38., Height-132.), FVector(10.,10.,294.), Yaw);
			else
				Place(Crags, At(X,238.,160.), FVector(517.,306.,384.), Yaw+S*8.);
		}
		if (bIntact)
		{
			for (double S : {-1.,1.})
			{
				Place(Stonework,At(S*495.,0.,182.),FVector(118.,114.,31.),Yaw);
				Place(Rubble,At(S*495.,0.,205.),FVector(105.,104.,21.),Yaw);
			}
			Place(Arches, At(0.,128.,Top+Opening*.52-14.), FVector(Opening*2.+143.,163.,Opening*1.04),Yaw);
			Place(Trim, At(0.,45.,Top+Opening*.89), FVector(98.,38.,147.),Yaw);
			for (double S : {-1.,1.})
				Place(Stonework, At(S*Opening*.52,127.,Top+Opening*1.03), FVector(Opening*1.2,177.,44.),Yaw);
		}
		// Overlapping cliff faces obscure the bright horizon without closing the skylight.
		for (int32 I = -1; I <= 1; ++I)
		{
			const double H = Wear.FRandRange(1260,2240);
			Place(Cliffs, At(I*1040.+Wear.FRandRange(-100,100), I ? 767. : 1050., H*.5-358.),
				FVector(1550.,832.,H),Yaw+Wear.FRandRange(-14,14)+(Side%2)*180.);
		}
		for (double S : {-1.,1.})
		{
			Place(Crags,At(Span*.40*S,290.,255.),FVector(555.,414.,Wear.FRandRange(414,590)),Yaw+S*21.);
			Place(Cliffs,At(Span*.52*S,624.,226.),FVector(1050.,812.,Wear.FRandRange(865,1150)),Yaw+S*23.);
			if (bIntact)
			{
				// Return the arch into the rock with stepped blocks and a broken pilaster.
				const double Shoulder = S * (Opening + 226.);
				const int32 Courses = S < 0. ? 8 : 6;
				for (int32 Tier = 0; Tier < Courses; ++Tier)
					Place(Stonework, At(Shoulder, 167., 90. + Tier*62.),
						FVector(278.-Tier*9., 176., 66.), Yaw+180.*(Tier%2));
				Place(Columns, At(Shoulder+S*79., 139., Courses*29.+39.),
					FVector(135., 147., Courses*58.+85.), Yaw+180.);
				Place(Stonework, At(Shoulder+S*79., 139., Courses*58.+90.),
					FVector(153., 165., 32.), Yaw);
			}
			Place(Crags,At(Span*.42*S,302.,166.),FVector(492.,394.,S>0 ? 421. : 489.),Yaw-S*43.);
			Place(Crags,At(Span*.39*S,112.,159.),FVector(265.,215.,Wear.FRandRange(260,417)),Yaw-S*9.);
		}
		const FVector Corner = At(Span*.5,0.,0.);
		for (int32 I=0; I<5; ++I)
			Place(Stonework, Corner+FVector(0,0,22+I*44),FVector(160.,158.,46.),Yaw+I*90.);
		Place(Stonework, Corner+FVector(0,0,227.),FVector(171.,171.,22.),Yaw);
		Place(Trim, Corner-Turn.RotateVector(FVector(61,61,-135)),FVector(94.,28.,135.),Yaw-45.);
	}

	// The uninterrupted collision deck stays flat. Alternate chipped paving and narrow
	// borders with a recessed-looking central course of finer cut slabs.
	for (int32 Row = 0; Row < 12; ++Row)
	{
		const double Y = (Row - 5.5) * 139.;
		for (double Left = -760.; Left < 759.;)
		{
			const double Right = FMath::Min(760.,Left+(Left == -760. && Row%2 ? 95. : 190.));
			const double X = (Left+Right)*.5;
			const bool bBorder = Row == 1 || Row == 10 || FMath::Abs(X)>590.;
			Place(bBorder ? Pavement.Get() : Flags.Get(), FVector(X,Y,-1.2+Wear.FRandRange(-.28,.28)),
				FVector(Right-Left-1.,138.,7.), 180.*Wear.RandRange(0,1));
			Left=Right;
		}
	}

}

void AAesirBossArenaPlatform::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// Main keeps the platform resident above the approach. Start the fires only on arrival.
	const auto* Player = UGameplayStatics::GetPlayerPawn(this, 0);
	if (!Player || FVector::DistSquared(Player->GetActorLocation(), GetActorLocation()) > FMath::Square(2500.)) return;
	SetActorTickEnabled(false);
	auto* System = HearthSystem.LoadSynchronous();
	if (!System) return;
	for (UNiagaraComponent* Fire : Hearths)
	{
		if (!Fire) continue;
		Fire->SetAsset(System);

		Fire->SetVariableMaterial(TEXT("User.Flame Material"), FlameMaterial);
		Fire->SetVariableFloat(TEXT("User.Flame Scale"), 1.9f);
		Fire->SetVariableFloat(TEXT("User.Lifetime Scale"), .92f);
		Fire->SetVariableFloat(TEXT("User.Spawn Rate"), 130.f);
		Fire->SetVariableFloat(TEXT("User.Smoke Spawn Scale"), .03f);
		Fire->SetVariableFloat(TEXT("User.Base Light Intentsity"), 0.f);
		Fire->Activate(true);
	}
}
