using UnrealBuildTool;

public class MassBattleEditorMCP : ModuleRules
{
	public MassBattleEditorMCP(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		if (Target.Version.MinorVersion >= 8)
		{
			PublicDependencyModuleNames.Add("MassCore");
		}
		else
		{
			PrivateDependencyModuleNames.Add("RHI");
		}
		if (Target.Version.MinorVersion >= 9)
		{
			PrivateDependencyModuleNames.Add("CascadeRuntime"); // UE 5.9 moved UParticleSystem out of Engine
		}
		
		
		
		PublicIncludePaths.AddRange(
			new string[] {
			}
		);
				
		PrivateIncludePaths.AddRange(
			new string[] {
			}
		);
			
		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"DeveloperSettings",
				
				"MassEntity",
				"MassAPI",
				"MassBattle",
				"MassBattleEditor"
			}
		);
			
		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"CoreUObject",
				"Engine",
				"InputCore",
				"Slate",
				"SlateCore",
				"UnrealEd",
				"EditorSubsystem",
				"Blutility",
				"UMG",
				"UMGEditor",
				"ToolMenus",
				"PropertyEditor",
				"Settings",
				"Niagara",
				"NiagaraEditor",
				"MassBattleATT",
				"MassBattleATTEditor",
				"MassBattleSingleTurretEditor",
				"MassBattleSingleTurretRuntime",
				"AnimationBlueprintLibrary",
				"MaterialEditor",
				"StructUtils",
				"InterchangeEngine", "InterchangeCore", "InterchangeNodes", "InterchangePipelines", "GLTFCore",
				"AssetTools",
				"AssetRegistry",
				"MeshUtilities",
				"SkeletalMeshUtilitiesCommon",
				"MeshConversion",
				"MeshDescription",
				"SkeletalMeshDescription",
				"StaticMeshDescription",
				"Json",
				"PropertyPath",
				"JsonUtilities",
				"Sockets",
				"Networking"
			}
		);
	}
}
