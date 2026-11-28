using System.IO;
using UnrealBuildTool;

public class AnvilEditor : ModuleRules
{
	public AnvilEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// Private sources are grouped in sub-folders (Mode/, Tools/) and include each other relative to Private/.
		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "Private"));

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"Slate",
			"SlateCore",
			"UnrealEd",
			"LevelEditor",
			"EditorFramework",
			"EditorStyle",
			"ToolMenus",
			"PropertyEditor",
			"InteractiveToolsFramework",
			"EditorInteractiveToolsFramework",
			"GeometryCore",
			"DynamicMesh",
			"GeometryFramework",
			"MeshDescription",
			"StaticMeshDescription",
			"MeshConversion",
			"RenderCore",
			"RHI",
			"AssetRegistry",
			"AssetTools",
			"ContentBrowser",
			"Projects",
			"AnvilRuntime"
		});
	}
}
