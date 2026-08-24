// Copyright 2026 3DAW. All Rights Reserved.

using UnrealBuildTool;
using System.IO;

public class RRFGI : ModuleRules
{
	public RRFGI(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;

		PublicIncludePaths.Add(Path.Combine(ModuleDirectory, "Public"));
		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "Private"));
		PrivateIncludePaths.Add(Path.Combine(EngineDirectory, "Source/Runtime/Renderer/Private"));
		PrivateIncludePaths.Add(Path.Combine(EngineDirectory, "Source/Runtime/Renderer/Internal"));

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"RenderCore",
			"RHI",
			"Renderer",
			"Projects",
			"RRFGIShaders"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Renderer",
			"RenderCore",
			"RHI",
			"Engine",
			"DeveloperSettings",
			"MeshDescription",
			"Landscape",
			"HeadMountedDisplay"
		});

		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[]
			{
				"UnrealEd",
				"BSPUtils",
				"PropertyEditor",
				"Slate",
				"SlateCore"
			});
		}
	}
}
