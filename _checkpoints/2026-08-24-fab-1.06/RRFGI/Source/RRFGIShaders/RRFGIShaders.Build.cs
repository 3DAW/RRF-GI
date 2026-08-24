// Copyright 2026 3DAW. All Rights Reserved.

using UnrealBuildTool;
using System.IO;

public class RRFGIShaders : ModuleRules
{
	public RRFGIShaders(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"RenderCore",
			"RHI",
			"Renderer",
			"Projects"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Renderer"
		});
	}
}
