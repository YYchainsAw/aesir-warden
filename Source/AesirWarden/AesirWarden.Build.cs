// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;
using System.IO;

public class AesirWarden : ModuleRules
{
	public AesirWarden(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"UMG",
			"Slate",
			"SlateCore",
			"GameplayTags",
			"GameplayAbilities",
			"GameplayTasks",
			"MotionWarping"
		});

		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[] {
				"UnrealEd", "UMGEditor", "KismetCompiler", "AssetRegistry", "BehaviorTreeEditor", "AIGraph", "AnimGraph", "BlueprintGraph", "ControlRig"
			});
		}

		PrivateDependencyModuleNames.AddRange(new string[] {
			"AnimGraphRuntime",
			"Niagara",
			"NiagaraShader",
			"RenderCore",
			"RHI",
			"NavigationSystem",
			"LevelSequence",
			"MovieScene",
			"MoviePlayer",
			"HTTP",
			"Json",
			"JsonUtilities",
			"Sockets"
		});

		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicSystemLibraries.Add("bcrypt.lib");
			PublicSystemLibraries.Add("crypt32.lib");
			PublicSystemLibraries.AddRange(new[] { "sapi.lib", "ole32.lib", "winmm.lib" });

			string BossPolicyRoot = Path.GetFullPath(Path.Combine(
				ModuleDirectory, "..", "..", "ThirdParty", "BossPolicy"));
			string FastDirectory = Path.Combine(BossPolicyRoot, "WindowsFast");
			string FastManifest = Path.Combine(FastDirectory, "release-manifest.json");
			ExternalDependencies.Add(FastManifest);
			bool UseFastActor = File.Exists(FastManifest);
			if (UseFastActor)
			{
				// Pin the reviewed actor build independently from the original DefaultGame.ini release.
				PrivateDefinitions.Add("AESIR_BOSS_FAST_EXE=\"942833accebd2c3abc006bab56900e91d5e523f10c5eb83a79fc70b70aa25d00\"");
				PrivateDefinitions.Add("AESIR_BOSS_FAST_MANIFEST=\"720cdd8704cc42c6df9a075498d546b88430a059ba7a860a254a1b1aea172e20\"");
			}
			if (!Target.bBuildEditor)
			{
				string BossPolicyDirectory = UseFastActor ? FastDirectory : Path.Combine(BossPolicyRoot, "Windows");
				// Re-evaluate the receipt when a runtime is restored after an earlier BT-only build.
				ExternalDependencies.Add(Path.Combine(BossPolicyDirectory, "release-manifest.json"));
				if (Directory.Exists(BossPolicyDirectory))
				{
					foreach (string SourceFile in Directory.EnumerateFiles(
						BossPolicyDirectory, "*", SearchOption.AllDirectories))
					{
						string RelativePath = Path.GetRelativePath(BossPolicyDirectory, SourceFile).Replace('\\', '/');
						RuntimeDependencies.Add("$(TargetOutputDir)/BossPolicy/" + RelativePath,
							SourceFile, StagedFileType.NonUFS);
						ExternalDependencies.Add(SourceFile);
					}
				}
			}
		}

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });
		
		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
