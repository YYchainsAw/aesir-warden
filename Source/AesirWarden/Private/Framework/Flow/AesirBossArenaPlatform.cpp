// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirBossArenaPlatform.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
constexpr double Width = 1640.;
constexpr double Depth = 1800.;
constexpr double WallThickness = 72.;
constexpr double SideX = (Width - WallThickness) * .5;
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
	const double TileWidth = Width / TileCount;
	const double TileDepth = Depth / TileCount;
	AddStone(TEXT("Foundation"), FVector(0, 0, -82), FVector(Width, Depth, 164), Limestone.Object, true);
	for (int32 Row = 0; Row < TileCount; ++Row)
	{
		for (int32 Column = 0; Column < TileCount; ++Column)
		{
			const FName TileName(*FString::Printf(TEXT("Paver_%d_%d"), Row, Column));
			const FVector Center((Column + 0.5) * TileWidth - Width * 0.5,
				(Row + 0.5) * TileDepth - Depth * 0.5, -3);
			AddStone(TileName, Center, FVector(TileWidth - 3, TileDepth - 3, 8), Paving.Object, false);
		}
	}

	constexpr double WallHeight = 158.0;
	AddStone(TEXT("WestWall"), FVector(-SideX, 0, WallHeight * 0.5), FVector(WallThickness, Depth, WallHeight), Limestone.Object, true);
	AddStone(TEXT("EastWall"), FVector(SideX, 0, WallHeight * 0.5), FVector(WallThickness, Depth, WallHeight), Limestone.Object, true);
	AddStone(TEXT("SouthWall"), FVector(0, -EndY, WallHeight * 0.5), FVector(Width, WallThickness, WallHeight), Limestone.Object, true);
	AddStone(TEXT("NorthWall"), FVector(0, EndY, WallHeight * 0.5), FVector(Width, WallThickness, WallHeight), Limestone.Object, true);

	for (int32 Corner = 0; Corner < 4; ++Corner)
	{
		const FVector Position(Corner < 2 ? -SideX : SideX, Corner % 2 == 0 ? -EndY : EndY, 108);
		AddStone(*FString::Printf(TEXT("CornerPier_%d"), Corner), Position,
			FVector(146, 146, 216), Limestone.Object, true);

		UPointLightComponent* Light = CreateDefaultSubobject<UPointLightComponent>(*FString::Printf(TEXT("CornerLight_%d"), Corner));
		Light->SetupAttachment(PlatformRoot);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetRelativeLocation(Position + FVector(0, 0, 164));
		Light->SetLightColor(FLinearColor(1.f, 0.37f, 0.095f));
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(3400.f);
		Light->SetAttenuationRadius(615.f);
		Light->SetCastShadows(false);
	}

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
		"/Game/MS/3D/Medieval_Church_Ruin_Column_02_xjtrfc1s/SM_Medieval_Church_Ruin_External_Column_02_xjtrfc1s_N1.SM_Medieval_Church_Ruin_External_Column_02_xjtrfc1s_N1"));
	Columns = Batch(TEXT("ArenaColumns"), ColumnsMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> ArchesMesh(TEXT(
		"/Game/MS/3D/Modular_Church_Ruin_Stone_Arch_02_xjurabvs/SM_Modular_Church_Ruin_Stone_Arch_02_xjurabvs_00_N1.SM_Modular_Church_Ruin_Stone_Arch_02_xjurabvs_00_N1"));
	Arches = Batch(TEXT("ArenaArches"), ArchesMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> FlamesMesh(TEXT(
		"/Game/CustomAssets/FX/Candles_FX/SM_FlameCard_01_N1.SM_FlameCard_01_N1"));
	Flames = Batch(TEXT("ArenaFlames"), FlamesMesh.Object);
	static ConstructorHelpers::FObjectFinder<UStaticMesh> RubbleMesh(TEXT(
		"/Game/MS/3D/Limestone_Rubble_ubxbejwda/SM_Limestone_Rubble_N1.SM_Limestone_Rubble_N1"));
	Rubble = Batch(TEXT("ArenaRubble"), RubbleMesh.Object);
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Brass(TEXT(
		"/Game/Aesir/Maps/PreviewMaterials/MI_StageBrass.MI_StageBrass"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Fire(TEXT(
		"/Game/CustomAssets/Campfire/MI_MenuCampfireFlames.MI_MenuCampfireFlames"));
	Inlay = Batch(TEXT("ArenaInlay"), Cube.Object);
	Inlay->SetMaterial(0, Brass.Object);
	Inlay->SetCastShadow(false);
	Flames->SetMaterial(0, Fire.Object);
	Flames->SetCastShadow(false);
	Flags->SetCastShadow(false);
}

void AAesirBossArenaPlatform::PreRegisterAllComponents()
{
	Super::PreRegisterAllComponents();
	// Main streams this placed actor. Populate once before registration, including
	// cooked loads that skip construction scripts. Keep the original collision hulls.
	if (!Stonework || Stonework->GetInstanceCount() || !Stonework->GetStaticMesh()) return;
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
		for (int32 Course = 0; Course < 4; ++Course)
		{
			// Staggered joints with half blocks at the ends of alternating courses.
			const double Step = Span / 6.;
			const double Start = -.5 * Span;
			const double End = .5 * Span;
			for (double Left = Start; Left < End - 1.;)
			{
				const double Right = FMath::Min(End, Left + (Left == Start && Course % 2 ? .5 : 1.) * Step);
				Place(Stonework, At((Left + Right) * .5, 0., 20. + Course * 40.),
					FVector(Right - Left + 2., 86., 43.), Yaw + (Course % 2) * 180.);
				Left = Right;
			}
		}
		for (int32 I = 0; I < 7; ++I)
			Place(Stonework, At((I - 3) * Span / 7., 0., 166.), FVector(Span / 7., 95., 21.), Yaw);

		// The north arch frames Recall. Leave gaps between the side ruins for the distant cliffs.
		const double Opening = Side % 2 ? 333. : 425.;
		const double Top = Side % 2 ? 495. : 595.;
		for (double S : {-1., 1.})
		{
			Place(Columns, At(S * Opening, 112., (Top - 130.) * .5),
				FVector(156., 156., Top + 130.), Yaw);
			Place(Rubble, At(S * Span * .31, -59., 2.), FVector(235., 81., 14.), Yaw + S * 6.);
		}
		Place(Arches, At(0., 112., Top + Opening * .52 - 14.),
			FVector(Opening * 2. + 138., 156., Opening * 1.04), Yaw);
		const FVector Corner = At(Span * .5, 0., 0.);
		for (int32 I = 0; I < 5; ++I)
			Place(Stonework, Corner + FVector(0, 0, 22 + I * 44), FVector(160., 158., 46.), Yaw + I * 90.);
		Place(Stonework, Corner + FVector(0, 0, 227.), FVector(171., 171., 22.), Yaw);
		for (double Angle : {45., 135.})
			Place(Flames, Corner + FVector(0., 0., 290.), FVector(120., 120., 131.), Angle);
	}

	// Set the worn flags just above the old paving. No physics seams underfoot.
	for (int32 Row = 0; Row < 9; ++Row)
		for (int32 Col = 0; Col < 8; ++Col)
			Place(Flags, FVector((Col - 3.5) * 190., (Row - 4.) * 186., -.65),
				FVector(190., 186., 5.), ((Row + Col) % 2) * 180.);

	// A broken compass rose gives the player a fixed center reference during lock-on.
	constexpr int32 Segments = 64;
	constexpr double Arc = 360. / Segments;
	for (int32 I = 0; I < Segments; ++I)
	{
		const double Angle = Arc * I;
		const FVector Radial = FRotator(0., Angle, 0.).Vector();
		auto Mark = [&](double Radius, double Length, double Thickness, double Rotation)
		{
			Place(Inlay, Radial * Radius + FVector(0., 0., 2.05), FVector(Length, Thickness, .65), Angle + Rotation);
		};
		Mark(364., 35.65, 5., 90.);
		if (I % 8 != 0) Mark(340., 32.9, 2.5, 90.);
		if (I % 8 == 0)
		{
			Mark(340., 24., 24., 45.);
			Mark(295., 51., 4., 0.);
			Mark(386., 29., 8., 0.);
		}
		else Mark(353., I % 4 ? 8. : 14., 2.7, 0.);
	}
}
