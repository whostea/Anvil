using UnrealBuildTool;

public class AnvilRuntime : ModuleRules
{
	public AnvilRuntime(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"GeometryCore",
			"DynamicMesh",
			"GeometryFramework"
		});

		// The generated static mesh is (re)built from the brush in the editor only; a packaged game loads it cooked.
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new string[]
			{
				"MeshDescription",
				"StaticMeshDescription",
				"MeshConversion"
			});
		}
	}
}
