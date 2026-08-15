using UnrealBuildTool;
using System.IO;

public class RRFGIShaders : ModuleRules
{
	public RRFGIShaders(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"RenderCore",
			"RHI",
			"Projects"
		});

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Renderer"
		});
	}
}
