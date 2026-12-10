// Copyright (c) 2026 YYchainsAw. All rights reserved.

#include "Framework/Flow/AesirBossArenaPlatform.h"

#include "Components/PointLightComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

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

	constexpr double Width = 1640.0;
	constexpr double Depth = 1800.0;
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

	constexpr double WallThickness = 72.0;
	constexpr double WallHeight = 158.0;
	const double SideX = (Width - WallThickness) * 0.5;
	const double EndY = (Depth - WallThickness) * 0.5;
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
		Light->SetRelativeLocation(Position + FVector(0, 0, 125));
		Light->SetLightColor(FLinearColor(1.0f, 0.62f, 0.29f));
		Light->SetIntensity(850.0f);
		Light->SetAttenuationRadius(470.0f);
		Light->SetCastShadows(false);
	}
}
