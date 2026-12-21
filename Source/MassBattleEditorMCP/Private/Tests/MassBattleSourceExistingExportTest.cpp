#include "MassBattleUnitSource.h"
#include "MassBattleUnitMCPApi.h"
#include "MassBattleATTDataAsset.h"
#include "DataAssets/MassBattleAgentConfigDataAsset.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Texture2D.h"
#include "Engine/Blueprint.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/StaticMesh.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "ObjectTools.h"
#include "Rendering/MassBattleAgentRenderer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshCompiler.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMassBattleSourceExistingExportTest, "MassBattle.MCP.SourceExistingExport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMassBattleSourceExistingExportTest::RunTest(const FString& Parameters)
{
	const FString SourcePath = TEXT("/Game/__MCPExistingExportTest/BP_Source");
	const FString UnitPath = TEXT("/Game/__MCPExistingExportTest/DA_Unit");
	const FString OtherPath = TEXT("/Game/__MCPExistingExportTest/OtherAsset");
	if (LoadObject<UObject>(nullptr, *SourcePath) || LoadObject<UObject>(nullptr, *UnitPath)
		|| LoadObject<UObject>(nullptr, *OtherPath))
	{
		AddError(TEXT("Test fixture already exists."));
		return false;
	}
	UMassBattleATTDataAsset* VatFixture = NewObject<UMassBattleATTDataAsset>(
		CreatePackage(TEXT("/Game/__MCPExistingExportTest/VAT")), TEXT("VAT"), RF_Public | RF_Standalone);
	UMassBattleUnitMCPApi::MCP_UnitCreate(TEXT("{\"asset_type\":\"source_actor\",\"unit_path\":\"/Game/__MCPExistingExportTest/BP_Source\",\"export_path\":\"/Game/__MCPExistingExportTest/DA_Unit\",\"vat_data_asset\":\"/Game/__MCPExistingExportTest/VAT.VAT\"}"), false);
	AMassBattleUnitSource* Source = AMassBattleUnitSource::Resolve(LoadObject<UObject>(nullptr, *SourcePath));
	if (!TestNotNull(TEXT("Source created"), Source)) return false;
	TestTrue(TEXT("Source retains the selected VAT data"), Source->VATData == VatFixture);
	TestEqual(TEXT("VAT driver is configured"), Source->VATDriver.ComponentProperty, FName(TEXT("SourceModel")));
	TestNotNull(TEXT("Skeletal source component is created"), CastChecked<UBlueprint>(Source->GetSourceAsset())->SimpleConstructionScript->FindSCSNode(TEXT("SourceModel")));
	Source->VATData = nullptr;
	UMassBattleAgentConfigDataAsset* Existing = NewObject<UMassBattleAgentConfigDataAsset>(
		CreatePackage(*UnitPath), TEXT("DA_Unit"), RF_Public | RF_Standalone);
	FAssetRegistryModule::AssetCreated(Existing);
	UTexture2D* Other = NewObject<UTexture2D>(CreatePackage(*OtherPath), TEXT("OtherAsset"), RF_Public | RF_Standalone);
	FAssetRegistryModule::AssetCreated(Other);
	ON_SCOPE_EXIT
	{
		Source->ExportedUnit = nullptr;
		ObjectTools::DeleteObjects({ Source->GetSourceAsset(), Existing, Other, VatFixture }, false);
	};

	Existing->StyleType.Index = 17;
	Source->UnitData->StyleType.Index = 22;
	const FString Result = UMassBattleUnitMCPApi::UpdateSource(Source, false, false);
	TSharedPtr<FJsonObject> Report;
	const bool bParsed = FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Result), Report);
	if (!TestTrue(TEXT("Export succeeds"), bParsed && Report.IsValid() && Report->GetBoolField(TEXT("success")))) return false;
	TestFalse(TEXT("Parameter export does not report a VAT rebake"), Report->GetBoolField(TEXT("vat_rebaked")));
	TestTrue(TEXT("Existing unit object is retained"), Source->ExportedUnit == Existing);
	TestEqual(TEXT("Source data updates existing unit"), Existing->StyleType.Index, 22);
	Existing->Scaling.Scale = 7.0f;
	Source->UnitData->StyleType.Index = 23;
	UMassBattleUnitMCPApi::UpdateSource(Source, false);
	TestEqual(TEXT("Subsequent source change is exported"), Existing->StyleType.Index, 23);
	TestEqual(TEXT("Export restores BP scale"), Existing->Scaling.Scale, Source->UnitData->Scaling.Scale);
	Existing->StyleType.Index = 77;
	Existing->Attack.CoolDown = 237;
	Source->UnitData->Attack.CoolDown = 10;
	Source->UnitData->Attack.Range = 51;
	const FString Attack = TEXT("{\"Data\":{\"Attack\":{\"Range\":321}}}");
	const FString Applied = UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(SourcePath, Attack, false);
	if (!TestTrue(*Applied, FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Applied), Report)
		&& Report->GetBoolField(TEXT("success")))) return false;
	TestTrue(TEXT("Attack reaches BP and Mass"), Source->UnitData->Attack.Range == 321 && Existing->Attack.Range == 321);
	TestEqual(TEXT("Unrelated field preserved"), Existing->StyleType.Index, 77);
	TestTrue(TEXT("Sibling attack field preserved"), Existing->Attack.CoolDown == 237);
	TestEqual(TEXT("One field in exported diff"), Report->GetArrayField(TEXT("applied_diff")).Num(), 1);
	TestFalse(TEXT("Attack skips scale"), Report->GetBoolField(TEXT("render_scale_baked")));
	TestFalse(TEXT("Attack skips VAT"), Report->GetBoolField(TEXT("vat_rebaked")));
	Existing->Attack.Range = 1;
	UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(SourcePath, Attack, false);
	TestTrue(TEXT("Same BP value repairs requested Mass field"), Existing->Attack.Range == 321);
	const FString Repeat = UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(SourcePath, Attack, true);
	TestTrue(*Repeat, FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Repeat), Report)
		&& Report->GetBoolField(TEXT("success")) && !Report->GetBoolField(TEXT("saved"))
		&& !Report->HasField(TEXT("plan_id")) && Report->GetArrayField(TEXT("applied_diff")).IsEmpty());
	Source->VATData = NewObject<UMassBattleATTDataAsset>();
	const FString MissingDriver = UMassBattleUnitMCPApi::UpdateSource(Source, false);
	TestTrue(TEXT("VAT export requires the selected driver"), MissingDriver.Contains(TEXT("VAT driver")));
	TestTrue(TEXT("Rejected VAT export preserves the output"), Source->ExportedUnit == Existing);
	Source->VATData = nullptr;

	Source->ExportPath = OtherPath;
	const FString Rejected = UMassBattleUnitMCPApi::UpdateSource(Source, false);
	TestTrue(TEXT("Different asset type is rejected"), Rejected.Contains(TEXT("different type")));
	TestTrue(TEXT("Failed export preserves the existing association"), Source->ExportedUnit == Existing);
	TestTrue(TEXT("Other asset survives"), LoadObject<UObject>(nullptr, *OtherPath) == Other);
	return !HasAnyErrors();
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMassBattleSourceRenderScaleTest, "MassBattle.MCP.SourceRenderScale",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMassBattleSourceRenderScaleTest::RunTest(const FString& Parameters)
{
	const FString Folder = TEXT("/Game/__MCPSourceRenderScaleTest");
	const FString SourcePath = Folder / TEXT("BP_Source");
	const FString RendererPath = Folder / TEXT("BP_Renderer");
	UStaticMesh* OriginalMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!TestNotNull(TEXT("Fixture mesh"), OriginalMesh)) return false;
	UBlueprint* InputRenderer = FKismetEditorUtilities::CreateBlueprint(AMassBattleAgentRenderer::StaticClass(),
		CreatePackage(*RendererPath), TEXT("BP_Renderer"), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("Fixture renderer"), InputRenderer)) return false;
	auto* InputDefaults = InputRenderer->GeneratedClass->GetDefaultObject<AMassBattleAgentRenderer>();
	InputDefaults->AgentMesh = OriginalMesh;

	UMassBattleUnitMCPApi::MCP_UnitCreate(TEXT("{\"asset_type\":\"source_actor\",\"unit_path\":\"/Game/__MCPSourceRenderScaleTest/BP_Source\",\"export_path\":\"/Game/__MCPSourceRenderScaleTest/DA_Unit\"}"), false);
	AMassBattleUnitSource* Source = AMassBattleUnitSource::Resolve(LoadObject<UObject>(nullptr, *SourcePath));
	if (!TestNotNull(TEXT("Fixture Source"), Source)) return false;
	Source->UnitData->Visualize.RendererClass = InputRenderer->GeneratedClass.Get();
	Source->UnitData->Scaling.Scale = 0.5f;
	Source->UnitData->Collider.Radius = 40.0f;

	const FString Result = UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(SourcePath,
		TEXT("{\"bake_render_scale\":true}"), false);
	TSharedPtr<FJsonObject> Report;
	const bool bParsed = FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Result), Report);
	if (!TestTrue(*Result, bParsed && Report.IsValid() && Report->GetBoolField(TEXT("success")))) return false;
	UMassBattleAgentConfigDataAsset* Output = Source->ExportedUnit;
	if (!TestNotNull(TEXT("Unit is exported"), Output)) return false;
	auto* OutputClass = Output->Visualize.RendererClass.LoadSynchronous();
	if (!TestNotNull(TEXT("Compiled renderer"), OutputClass)) return false;
	UStaticMesh* OutputMesh = OutputClass->GetDefaultObject<AMassBattleAgentRenderer>()->AgentMesh;
	if (!TestNotNull(TEXT("Compiled mesh"), OutputMesh)) return false;
	ON_SCOPE_EXIT
	{
		Source->ExportedUnit = nullptr;
		ObjectTools::DeleteObjects({ Source->GetSourceAsset(), Output, OutputClass->ClassGeneratedBy,
			OutputMesh, InputRenderer }, false);
	};
	FStaticMeshCompilingManager::Get().FinishCompilation({ OutputMesh });
	TestEqual(TEXT("Runtime scale"), Output->Scaling.Scale, 1.0f);
	TestTrue(TEXT("Renderer transform is identity scale"), Output->Visualize.Transform.GetScale3D() == FVector3f::OneVector);
	TestEqual(TEXT("World collider radius"), Output->Collider.Radius, 20.0f);
	TestEqual(TEXT("Authored scale"), Source->UnitData->Scaling.Scale, 0.5f);
	TestTrue(TEXT("Original renderer binding"), InputDefaults->AgentMesh == OriginalMesh);
	TestTrue(TEXT("Render bounds follow authored scale"),
		OutputMesh->GetBounds().BoxExtent.Equals(OriginalMesh->GetBounds().BoxExtent * 0.5));

	Output->Visualize.Transform.SetScale3D(FVector3f(0.5f));
	Output->Scaling.Scale = 0.5f;
	UMassBattleUnitMCPApi::UpdateSource(Source, false, false);
	TestTrue(TEXT("Re-export clears stale instance scale"), Output->Visualize.Transform.GetScale3D().Equals(FVector3f::OneVector));
	TestEqual(TEXT("Re-export clears stale unit scale"), Output->Scaling.Scale, 1.0f);
	FStaticMeshCompilingManager::Get().FinishCompilation({ OutputMesh });
	TestTrue(TEXT("Re-export does not compound the scale"),
		OutputMesh->GetBounds().BoxExtent.Equals(OriginalMesh->GetBounds().BoxExtent * 0.5));
	const auto OutputStyle = Output->StyleType.Index;
	Source->UnitData->StyleType.Index = OutputStyle + 1;
	const FString Resize = UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(SourcePath,
		TEXT("{\"bake_render_scale\":true,\"options\":{\"properties_only\":true},\"Scaling\":{\"Scale\":0.75}}"), false);
	TSharedPtr<FJsonObject> ResizeReport;
	TestTrue(*Resize, FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Resize), ResizeReport)
		&& ResizeReport.IsValid() && ResizeReport->GetBoolField(TEXT("success")));
	TestTrue(TEXT("Size changes trigger scale bake"), ResizeReport.IsValid() && ResizeReport->GetBoolField(TEXT("render_scale_baked")));
	TestEqual(TEXT("Size dependency updates collider"), Output->Collider.Radius, 30.0f);
	TestTrue(TEXT("New bounds use the original mesh"), OutputMesh->GetBounds().BoxExtent.Equals(OriginalMesh->GetBounds().BoxExtent * 0.75));
	TestEqual(TEXT("Size export preserves unrelated stats"), Output->StyleType.Index, OutputStyle);
	return !HasAnyErrors();
}
#endif
#if WITH_DEV_AUTOMATION_TESTS
#include "Components/SkeletalMeshComponent.h"
#include "Rendering/MassBattleSceneModel.h"
#include "Components/ChildActorComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SCS_Node.h"
#include "Engine/SkeletalMesh.h"
#include "EditorFramework/AssetImportData.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "PreviewScene.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMassBattleSceneImportTest, "MassBattle.MCP.SceneImport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FMassBattleSceneImportTest::RunTest(const FString&)
{
	const FString Path = TEXT("/Game/UnitSource/Common/VehicleFactory/AntiTankGun/EarlyAntiTankGun/BP_Source.BP_Source");
	UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *Path);
	auto* Source = BP ? AMassBattleUnitSource::Resolve(BP) : nullptr;
	if (!Source || !Source->Model->GetChildActorClass()) return false;
	UClass* Expected = Source->Model->GetChildActorClass();
	FPreviewScene Preview{FPreviewScene::ConstructionValues()};
	auto* Actor = Preview.GetWorld()->SpawnActor<AActor>(Expected, FTransform::Identity);
	if (!Actor) return false;
	TInlineComponentArray<USkeletalMeshComponent*> Parts(Actor);
	if (Parts.IsEmpty()) return false;
	auto* Import = Parts[0]->GetSkeletalMeshAsset()->GetAssetImportData();
	if (!Import || !FPaths::FileExists(Import->GetFirstFilename()))
	{
		AddError(TEXT("Missing original GLB for the scene test."));
		return false;
	}
	const FString Request = FString::Printf(TEXT("{\"source_glb\":\"%s\"}"), *Import->GetFirstFilename().ReplaceCharWithEscapedChar());
	auto Submit = [&]()
	{
		const FString Response = UMassBattleUnitMCPApi::MCP_UnitMergeUpdate(Path, Request, false);
		TSharedPtr<FJsonObject> Result;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Response), Result) || !Result->GetBoolField(TEXT("success")))
			AddError(Response);
		return Result;
	};
	auto* SCS = BP->SimpleConstructionScript.Get();
	for (int32 Count : {0, 1, 4})
	{
		TArray<USCS_Node*> Added;
		if (Count == 0)
		{
			Source = AMassBattleUnitSource::Resolve(BP);
			Source->Body->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
			Source->Model->SetRelativeLocation(FVector(300, 0, 0));
		}
		ON_SCOPE_EXIT
		{
			for (auto* Node : Added)
				if (SCS->GetAllNodes().Contains(Node)) SCS->RemoveNode(Node);
			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		};
		for (int32 i = 0; i < Count; ++i)
		{
			auto* Node = SCS->CreateNode(UStaticMeshComponent::StaticClass(), FName(*FString::Printf(TEXT("ExtraMesh%d"), i)));
			auto* Mesh = CastChecked<UStaticMeshComponent>(Node->ComponentTemplate);
			Mesh->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
			Mesh->SetRelativeLocation(FVector(400 * (i + 1), 0, 0));
			SCS->AddNode(Node);
			Added.Add(Node);
		}
		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
		auto Result = Submit();
		if (HasAnyErrors()) return false;
		Source = AMassBattleUnitSource::Resolve(BP);
		TestNull(TEXT("No extra native mesh"), Source->Body->GetStaticMesh());
		TestTrue(TEXT("No stale parent transform"), Source->Model->GetRelativeTransform().Equals(FTransform::Identity));
		TestTrue(TEXT("Source has the identical imported class"), Source->Model->GetChildActorClass().Get() == Expected);
		TestTrue(TEXT("Mass uses the identical imported class"), Source->ExportedUnit->Visualize.SoftBindingActorClass.Get() == Expected);
		for (auto* Node : Added) TestFalse(TEXT("Old component removed"), SCS->GetAllNodes().Contains(Node));
		Result = Submit();
		if (HasAnyErrors()) return false;
		TestTrue(TEXT("Repeated submit is clean"), Result->GetBoolField(TEXT("no_change")) && !Result->GetBoolField(TEXT("saved")) && !Result->GetBoolField(TEXT("model_reimported")));
		AddInfo(FString::Printf(TEXT("%d stale SCS components, same asset and binding, repeated submit unchanged"), Count));
	}
	return !HasAnyErrors();
}
#endif
